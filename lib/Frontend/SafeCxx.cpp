//===- SafeCxx.cpp - Safe C++'s units and its expression rules ------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0044. The safe functions of a C++ unit (§1): every function defined
// outside system headers under `-fweavec-safe`, each instantiation of a
// template defined there, and what `WEAVEC_SAFE` and `WEAVEC_GUARDED` say on
// a function or a class. Each is checked against the rules of single
// expressions here (§4: no raw owner, no pointer arithmetic, no cast that
// forges a pointer) and against the flow rules of SafeCxxFlow.cpp, its
// lambdas with it. The unit's functions and its classes' members are listed
// for the ledger (§12). RFC 0046: the unit's globals (§4), the calls that
// start threads the rules cannot follow, and the C functions that keep state
// of their own. Nothing here reaches the guard passes.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"
#include "SafeTypes.h"
#include "weavec/Frontend/UnsafeRegions.h"

#include "clang/AST/ASTLambda.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Mangle.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/TargetInfo.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/SaveAndRestore.h"

#include <functional>
#include <set>
#include <tuple>

namespace weavec::frontend {

// RFC 0046 G6, G7: measures what the thread rules cost and change (`-mllvm
// -weavec-thread-rules=0`); not a user's switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> threadRules("weavec-thread-rules",
                                       llvm::cl::init(true), llvm::cl::Hidden);
// RFC 0050 §2: what trusting the library's checked views buys (`-mllvm
// -weavec-trust-views=0`: RFC 0048's fast mode); not a user's switch.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static llvm::cl::opt<bool> trustViews("weavec-trust-views",
                                      llvm::cl::init(true), llvm::cl::Hidden);

namespace {

namespace rule {
constexpr llvm::StringLiteral Escape = "escape";
constexpr llvm::StringLiteral RawOwner = "raw-owner";
constexpr llvm::StringLiteral IntToPointer = "int-to-pointer";
constexpr llvm::StringLiteral PointerCast = "pointer-cast";
constexpr llvm::StringLiteral PointerBytes = "pointer-bytes";
constexpr llvm::StringLiteral UnionPointer = "union-pointer";
constexpr llvm::StringLiteral Variadic = "variadic";
constexpr llvm::StringLiteral NoAsm = "no-asm";
constexpr llvm::StringLiteral UnsafeBlock = "unsafe-block";
constexpr llvm::StringLiteral BadAnnotation = "bad-annotation";
constexpr llvm::StringLiteral NotModeled = "not-modeled";
constexpr llvm::StringLiteral ThreadShare = "thread-share";
constexpr llvm::StringLiteral ThreadLent = "thread-lent";
} // namespace rule

/// RFC 0046 §4: whether the initializer of a global with static storage
/// gives what it makes only views of literals and of other globals: it names
/// no local, no `thread_local`, and makes no view of a temporary. The
/// functions and constructors of the program it calls are read too.
class StaticViews {
public:
  /// `withCalls`: what it makes may hold callables, which `fixedCallables`
  /// reads.
  explicit StaticViews(CxxKinds &typeKinds, bool withCalls = false)
      : kinds(typeKinds), calls(withCalls) {}

  [[nodiscard]] bool only(const clang::Stmt *statement) {
    return leaves(statement, false);
  }

  /// Whether each callable the initializer puts in what it makes is a
  /// function, or a lambda that a call leaves as it was: one that is not
  /// `mutable`, and whose captures lead to nothing that can change. What the
  /// initializer reads or calls says nothing of the callables it holds.
  [[nodiscard]] bool fixedCallables(const clang::Stmt *statement) {
    if (statement == nullptr)
      return true;
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
      return !lambda->isMutable() &&
             llvm::all_of(
                 lambda->capture_inits(), [&](const clang::Expr *init) {
                   return !init->isGLValue() && kinds.frozen(init->getType());
                 });
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement)) {
      const clang::QualType type = expression->getType();
      const auto *construct =
          llvm::dyn_cast<clang::CXXConstructExpr>(expression);
      const clang::CXXRecordDecl *record =
          type.getNonReferenceType()->getAsCXXRecordDecl();
      const bool lambda = record != nullptr && record->isLambda();
      const bool copies =
          construct != nullptr &&
          construct->getConstructor()->isCopyOrMoveConstructor();
      if (record != nullptr && !lambda && !isLibrary(*record) &&
          !kinds.frozen(type) && !copies && construct != nullptr)
        return false;
      if (!lambda && !kinds.frozenViews(type.getNonReferenceType()) &&
          llvm::isa<clang::DeclRefExpr, clang::MemberExpr, clang::CallExpr>(
              expression))
        return type->isFunctionType();
      if (record != nullptr && !lambda && !isLibrary(*record) &&
          record->hasDefinition() && !copies && callable(*record))
        return false;
    }
    return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
      return fixedCallables(child);
    });
  }

private:
  CxxKinds &kinds;
  bool calls;
  llvm::SmallPtrSet<const clang::FunctionDecl *, 8> seen;

  [[nodiscard]] static bool callable(const clang::CXXRecordDecl &record) {
    return !record
                .lookup(
                    record.getASTContext().DeclarationNames.getCXXOperatorName(
                        clang::OO_Call))
                .empty() ||
           record.getDefinition()->getNumBases() != 0;
  }

  /// `inner`: in the body of a function the initializer calls, whose locals
  /// and parameters are its own (what it returns is checked there).
  [[nodiscard]] bool leaves(const clang::Stmt *statement, bool inner) {
    if (statement == nullptr)
      return true;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (variable == nullptr)
        return !llvm::isa<clang::BindingDecl>(named->getDecl()) || inner;
      if (variable->getTLSKind() != clang::VarDecl::TLS_None)
        return false;
      const clang::QualType type = variable->getType();
      return inner || variable->hasGlobalStorage() ||
             (!type->isReferenceType() && type->isScalarType() &&
              !type->isAnyPointerType());
    }
    if (llvm::isa<clang::CXXThisExpr>(statement))
      return inner;
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement))
      return llvm::all_of(lambda->capture_inits(),
                          [&](const clang::Expr *init) {
                            return leaves(init, inner);
                          }) &&
             (givesNumbers(*lambda) || leaves(lambda->getBody(), true));
    if (const auto *argument =
            llvm::dyn_cast<clang::CXXDefaultArgExpr>(statement))
      return leaves(argument->getExpr(), true);
    if (const auto *member =
            llvm::dyn_cast<clang::CXXDefaultInitExpr>(statement))
      return leaves(member->getExpr(), true);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee == nullptr || !body(*callee))
        return false;
      if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
          member != nullptr &&
          viewsTemporary(*call, member->getImplicitObjectArgument()))
        return false;
      if (llvm::any_of(call->arguments(), [&](const clang::Expr *given) {
            return viewsTemporary(*call, given);
          }))
        return false;
    }
    // (A `std::function` of a lambda that captures nothing holds nothing, and
    // making it runs none of its body.)
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
        expression != nullptr && kinds.erased(expression->getType()))
      if (const clang::LambdaExpr *lambda = CxxKinds::lambdaIn(expression);
          lambda != nullptr && lambda->capture_size() == 0)
        return true;
    // (Nor does making the pair of a map that has one.)
    if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(statement);
        made != nullptr && isLibrary(*made->getConstructor()) &&
        kinds.holdsErased(made->getType()) && body(*made->getConstructor()))
      return llvm::all_of(made->arguments(), [&](const clang::Expr *given) {
        const clang::LambdaExpr *lambda = CxxKinds::lambdaIn(given);
        return (lambda != nullptr && lambda->capture_size() == 0 &&
                kinds.copiesLambda(made->getType(), lambda->getType())) ||
               (!viewsTemporary(*made, given) && leaves(given, inner));
      });
    if (const auto *construct =
            llvm::dyn_cast<clang::CXXConstructExpr>(statement);
        construct != nullptr &&
        (!body(*construct->getConstructor()) ||
         llvm::any_of(construct->arguments(), [&](const clang::Expr *given) {
           return viewsTemporary(*construct, given);
         })))
      return false;
    return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
      return leaves(child, inner);
    });
  }

  /// A lambda that captures nothing, and that whoever calls it gets no view
  /// from: neither its result nor what it is given can hold one. (Its body may
  /// call what another file defines.)
  [[nodiscard]] bool givesNumbers(const clang::LambdaExpr &lambda) {
    const clang::CXXMethodDecl *call = lambda.getCallOperator();
    return lambda.capture_size() == 0 && call != nullptr &&
           !call->getType()->isDependentType() &&
           !call->getReturnType()->isDependentType() &&
           !CxxKinds::pointerLike(call->getReturnType()) &&
           !kinds.tracked(call->getReturnType()) &&
           llvm::all_of(call->parameters(), [](const clang::ParmVarDecl *each) {
             const clang::QualType type = each->getType();
             return !type->isDependentType() &&
                    (!CxxKinds::pointerLike(type) ||
                     type->getPointeeType().isConstQualified());
           });
  }

  /// A function of the program, whose body is here.
  [[nodiscard]] bool body(const clang::FunctionDecl &callee) {
    if (isLibrary(callee)) {
      const auto *constructor =
          llvm::dyn_cast<clang::CXXConstructorDecl>(&callee);
      return made(constructor != nullptr
                      ? constructor->getFunctionObjectParameterType()
                      : callee.getReturnType());
    }
    if (!seen.insert(callee.getCanonicalDecl()).second)
      return true;
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&callee);
        constructor != nullptr && !constructor->isUserProvided())
      return constructs(*constructor->getParent());
    const clang::FunctionDecl *definition = nullptr;
    if (!callee.hasBody(definition) || definition == nullptr)
      return false;
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(definition))
      for (const clang::CXXCtorInitializer *init : constructor->inits())
        if (!leaves(init->getInit(), true))
          return false;
    return leaves(definition->getBody(), true);
  }

  /// What a class's members are when a constructor says nothing of them.
  [[nodiscard]] bool constructs(const clang::CXXRecordDecl &record) {
    return !record.hasDefinition() ||
           llvm::all_of(record.getDefinition()->fields(),
                        [&](const clang::FieldDecl *field) {
                          return leaves(field->getInClassInitializer(), true);
                        });
  }

  /// A library function that makes an object of the program
  /// (`std::make_shared<Named>()`) runs one of its constructors, and the
  /// object is as immutable as what a `const` path shows of it.
  [[nodiscard]] bool made(clang::QualType type) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    if (specialization == nullptr || !isLibrary(*specialization))
      return true;
    for (const clang::QualType argument :
         CxxKinds::typeArguments(*specialization)) {
      const clang::CXXRecordDecl *record = argument->getAsCXXRecordDecl();
      if (record == nullptr || isLibrary(*record) || !record->hasDefinition())
        continue;
      if (!(calls ? kinds.frozenCalls(argument)
                  : kinds.frozenViews(argument)) ||
          !llvm::all_of(record->getDefinition()->ctors(),
                        [&](const clang::CXXConstructorDecl *constructor) {
                          return constructor->isDeleted() ||
                                 constructor->isCopyOrMoveConstructor() ||
                                 body(*constructor);
                        }) ||
          !constructs(*record))
        return false;
    }
    return true;
  }

  /// `made`, or what a call of it returns, may view a temporary it is given
  /// (and does not only copy it).
  [[nodiscard]] bool viewsTemporary(const clang::Expr &made,
                                    const clang::Expr *given) {
    const clang::Expr *const written = given;
    bool temporary = false;
    for (;;) {
      given = given->IgnoreParens();
      if (const auto *bound =
              llvm::dyn_cast<clang::MaterializeTemporaryExpr>(given)) {
        temporary = true;
        given = bound->getSubExpr();
      } else if (const auto *cast =
                     llvm::dyn_cast<clang::ImplicitCastExpr>(given)) {
        given = cast->getSubExpr();
      } else if (const auto *member =
                     llvm::dyn_cast<clang::MemberExpr>(given)) {
        if (member->isArrow())
          return false;
        given = member->getBase();
      } else {
        break;
      }
    }
    if (!temporary || !kinds.tracked(made.getType()))
      return false;
    const clang::QualType type = made.getType();
    const clang::QualType from = given->getType();
    if (kinds.copiesLambda(type, from))
      return kinds.tracked(from);
    // (The address of a function is a value.)
    if (from->isFunctionPointerType() || from->isMemberPointerType() ||
        from->isNullPtrType())
      return false;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || from->isArrayType() ||
        clang::ASTContext::hasSameUnqualifiedType(type, from))
      return record == nullptr || from->isArrayType();
    // A container copies the elements of a list of them, and a library
    // template what it holds by value.
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
    if (specialization != nullptr && isLibrary(*record)) {
      const auto *list =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
              from->getAsCXXRecordDecl());
      if (list != nullptr && isLibrary(*list) && kinds.holdsOwners(type) &&
          !kinds.holdsOwners(from))
        return false;
      if (llvm::any_of(CxxKinds::typeArguments(*specialization),
                       [&](clang::QualType argument) {
                         return clang::ASTContext::hasSameUnqualifiedType(
                             argument, from);
                       }))
        return false;
    }
    if (!kinds.mayBorrow(record, from))
      return false;
    // (A pair makes each half from the argument for it.)
    const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(&made);
    if (construct == nullptr)
      return true;
    unsigned index = 0;
    while (index < construct->getNumArgs() &&
           construct->getArg(index) != written)
      ++index;
    return index == construct->getNumArgs() ||
           kinds.keepsGiven(*record, from, index, construct->getNumArgs(),
                            construct->getArg(0)->getType());
  }
};

/// RFC 0069 §4: a function that keeps what a parameter refers to
/// (WEAVEC_ESCAPES) goes only where the type of the pointer says so too: its
/// callers give it their locals otherwise.
class KeepersGiven final : public CodeVisitor<KeepersGiven> {
public:
  using Error = std::function<void(clang::SourceLocation, llvm::StringRef,
                                   const std::string &, const std::string &)>;
  KeepersGiven(clang::ASTContext &ast, CxxKinds &kinds, Error error)
      : ast(ast), kinds(kinds), error(std::move(error)) {}

  /// What the function whose body is visited returns.
  void returns(clang::QualType type) { result = type; }

  /// `value` is given to `declared` (or null), of `type`.
  void given(clang::QualType type, const clang::Decl *declared,
             const clang::Expr *value) {
    if (value == nullptr)
      return;
    type = type.getNonReferenceType();
    eachFunction(*value, [&](const clang::Expr &each) {
      bool all = true;
      for (const unsigned index : keptOf(each))
        all = all && keptThrough(type, declared, index, ast).has_value();
      if (all)
        said.insert(&each);
    });
  }

  // RecursiveASTVisitor's names.
  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitVarDecl(clang::VarDecl *variable) {
    given(variable->getType(), variable, variable->getInit());
    return true;
  }
  bool VisitInitListExpr(clang::InitListExpr *list) {
    const clang::InitListExpr *made =
        list->isSemanticForm() ? list : list->getSemanticForm();
    if (made == nullptr)
      return true;
    if (const auto *array = ast.getAsArrayType(made->getType())) {
      for (const clang::Expr *each : made->inits())
        given(array->getElementType(), nullptr, each);
    } else if (const clang::RecordDecl *record =
                   made->getType()->getAsRecordDecl();
               record != nullptr && !record->isUnion()) {
      const auto *object = llvm::dyn_cast<clang::CXXRecordDecl>(record);
      unsigned index = object == nullptr ? 0 : object->getNumBases();
      for (const clang::FieldDecl *field : record->fields())
        if (!field->isUnnamedBitField() && index < made->getNumInits())
          given(field->getType(), field, made->getInit(index++));
    }
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->getOpcode() == clang::BO_Assign) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(
          op->getLHS()->IgnoreParenImpCasts());
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
          op->getLHS()->IgnoreParenImpCasts());
      const clang::ValueDecl *declared = nullptr;
      if (member != nullptr)
        declared = member->getMemberDecl();
      else if (named != nullptr)
        declared = named->getDecl();
      given(op->getLHS()->getType(), declared, op->getRHS());
      compared(*op->getLHS());
    } else if (op->isEqualityOp()) {
      compared(*op->getLHS());
      compared(*op->getRHS());
    }
    return true;
  }
  bool VisitCastExpr(clang::CastExpr *cast) {
    if (cast->getCastKind() == clang::CK_PointerToBoolean ||
        cast->getCastKind() == clang::CK_ToVoid)
      compared(*cast->getSubExpr());
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    // (`(fast ? put : keep)(p)`: one type for both.)
    if (llvm::isa<clang::AbstractConditionalOperator>(
            call->getCallee()->IgnoreParenImpCasts()))
      given(call->getCallee()->getType(), nullptr, call->getCallee());
    else
      compared(*call->getCallee());
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr) {
      const auto *prototype = call->getCallee()->getType()->isPointerType()
                                  ? call->getCallee()
                                        ->getType()
                                        ->getPointeeType()
                                        ->getAs<clang::FunctionProtoType>()
                                  : nullptr;
      for (unsigned i = 0; prototype != nullptr && i < call->getNumArgs() &&
                           i < prototype->getNumParams();
           ++i)
        given(prototype->getParamType(i), nullptr, call->getArg(i));
      return true;
    }
    if (isLibrary(*callee)) {
      libraryCall(*call, *callee);
      return true;
    }
    const unsigned skip = objectArguments(*call);
    for (unsigned i = 0;
         i + skip < call->getNumArgs() && i < callee->getNumParams(); ++i) {
      given(callee->getParamDecl(i)->getType(), callee->getParamDecl(i),
            call->getArg(i + skip));
      if (callee->getPrimaryTemplate() != nullptr)
        eachFunction(*call->getArg(i + skip),
                     [&](const clang::Expr &each) { generic.insert(&each); });
    }
    return true;
  }
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *construct) {
    const clang::CXXConstructorDecl *made = construct->getConstructor();
    if (!isLibrary(*made)) {
      for (unsigned i = 0;
           i < construct->getNumArgs() && i < made->getNumParams(); ++i)
        given(made->getParamDecl(i)->getType(), made->getParamDecl(i),
              construct->getArg(i));
    } else if (kinds.erased(construct->getType())) {
      for (const clang::Expr *argument : construct->arguments())
        erased(*argument, construct->getType());
    }
    return true;
  }
  bool VisitReturnStmt(clang::ReturnStmt *statement) {
    if (!result.isNull())
      given(result, nullptr, statement->getRetValue());
    return true;
  }
  bool TraverseLambdaExpr(clang::LambdaExpr *lambda) {
    const llvm::SaveAndRestore<clang::QualType> of(
        result, lambda->getCallOperator()->getReturnType());
    return RecursiveASTVisitor::TraverseLambdaExpr(lambda);
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *named) {
    check(*named);
    return true;
  }
  bool VisitMemberExpr(clang::MemberExpr *member) {
    if (member->getType()->isFunctionPointerType())
      check(*member);
    return true;
  }
  // (`[](Node &WEAVEC_ESCAPES n) { … }`, converted to a pointer.)
  bool VisitCXXMemberCallExpr(clang::CXXMemberCallExpr *call) {
    check(*call);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  clang::ASTContext &ast;
  CxxKinds &kinds;
  Error error;
  /// What a type says, or a call names, or a comparison reads.
  llvm::DenseSet<const clang::Expr *> said;
  /// Given to a template's parameter, whose type is deduced.
  llvm::DenseSet<const clang::Expr *> generic;
  clang::QualType result;

  /// The function that a lambda with no captures converts to, if `e` is that.
  static const clang::FunctionDecl *converted(const clang::Expr &e) {
    const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(&e);
    const auto *conversion =
        call == nullptr ? nullptr
                        : llvm::dyn_cast_or_null<clang::CXXConversionDecl>(
                              call->getMethodDecl());
    return conversion == nullptr || !conversion->getParent()->isLambda()
               ? nullptr
               : conversion->getParent()->getLambdaCallOperator();
  }

  static bool keepsParameter(const clang::FunctionDecl &function,
                             unsigned index, const clang::ASTContext &ast) {
    const auto says =
        annotationsOf(function.getParamDecl(index)->getType(), ast);
    return hasAnnotation(says, EscapesAnnotation) &&
           !hasAnnotation(says, OwnedAnnotation);
  }

  /// The parameters that `function` keeps: those that say so, and objects of
  /// which it copies the callables (RFC 0053, amendment 219).
  llvm::SmallVector<unsigned, 2>
  keptBy(const clang::FunctionDecl &function) const {
    llvm::SmallVector<unsigned, 2> found =
        copiesCallables(ast, kinds, function);

    for (unsigned i = 0; i < function.getNumParams(); ++i)
      if (keepsParameter(function, i, ast) && !llvm::is_contained(found, i))
        found.push_back(i);
    llvm::sort(found);
    return found;
  }

  /// The function that `e` names, or the lambda's that it converts; or null.
  static const clang::FunctionDecl *functionOf(const clang::Expr &e) {
    if (const clang::FunctionDecl *function = converted(e))
      return function;
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&e);
    return named == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::FunctionDecl>(named->getDecl());
  }
  /// `function` keeps no more of its parameter `index` than callables that the
  /// object holds: what to write instead; empty if it keeps the object.
  std::string byValue(const clang::FunctionDecl *function,
                      unsigned index) const {
    if (function == nullptr || keepsParameter(*function, index, ast))
      return {};
    const clang::ParmVarDecl &parameter = *function->getParamDecl(index);
    // (Amendment 240: a callable that callers take to be in the result alone.)
    if (!parameter.getType()->isReferenceType())
      return "callers take a callable that is given by value to be only in "
             "what "
             "is returned: keep it nowhere else; or put this one in a type "
             "that returns none, and let it say what it keeps by its class";
    const std::string name = parameter.getName().empty()
                                 ? std::string("it")
                                 : parameter.getNameAsString();
    return "the callables in '" + name +
           "' are copied and kept: take it by value ('" +
           parameter.getType()
               .getNonReferenceType()
               .getUnqualifiedType()
               .getAsString(ast.getPrintingPolicy()) +
           " " + name +
           "'), there and where the function is called, so that callers give "
           "it no callable that uses their locals";
  }

  /// The parameters that the function `e` names or points to keeps.
  llvm::SmallVector<unsigned, 2> keptOf(const clang::Expr &e) const {
    llvm::SmallVector<unsigned, 2> found;
    if (const clang::FunctionDecl *function = functionOf(e)) {
      if (!isLibrary(*function))
        found = keptBy(*function);
      return found;
    }
    const clang::QualType type = e.getType();
    const auto *prototype =
        type->isPointerType()
            ? type->getPointeeType()->getAs<clang::FunctionProtoType>()
            : nullptr;
    for (unsigned i = 0; prototype != nullptr && i < prototype->getNumParams();
         ++i)
      if (keptThrough(e, i, ast))
        found.push_back(i);
    return found;
  }

  /// The functions, and the pointers to them, whose value `value` is.
  static void eachFunction(const clang::Expr &value,
                           llvm::function_ref<void(const clang::Expr &)> then) {
    const clang::Expr *e = value.IgnoreParenImpCasts();
    if (const auto *made = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
      e = made->getSubExpr()->IgnoreParenImpCasts();
    if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(e))
      e = cleanups->getSubExpr()->IgnoreParenImpCasts();
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && (op->getOpcode() == clang::UO_AddrOf ||
                          op->getOpcode() == clang::UO_Deref)) {
      eachFunction(*op->getSubExpr(), then);
      return;
    }
    if (const auto *either =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      eachFunction(*either->getTrueExpr(), then);
      eachFunction(*either->getFalseExpr(), then);
      return;
    }
    then(*e);
  }

  void compared(const clang::Expr &value) {
    eachFunction(value, [&](const clang::Expr &each) { said.insert(&each); });
  }

  void check(const clang::Expr &e) {
    const bool deduced = generic.contains(&e);
    if (said.contains(&e))
      return;
    const llvm::SmallVector<unsigned, 2> kept = keptOf(e);
    if (kept.empty() || !said.insert(&e).second)
      return;
    std::string instead = byValue(functionOf(e), kept.front());
    if (instead.empty())
      instead = deduced
                    ? "give the template a lambda that calls it and whose "
                      "parameter says WEAVEC_ESCAPES too"
                    : "write WEAVEC_ESCAPES on that parameter in the type of "
                      "the function pointer ('void (*add)(Node "
                      "&WEAVEC_ESCAPES n)'), or let the function keep a copy "
                      "or an index";
    error(e.getExprLoc(), rule::Escape,
          spelled(e) + " keeps its parameter " +
              std::to_string(kept.front() + 1) +
              (deduced ? ", and the template it is given to sees only its type"
                       : ", and the type of the pointer it is given to does "
                         "not say so"),
          instead);
  }

  std::string spelled(const clang::Expr &e) const {
    if (converted(e) != nullptr)
      return "the lambda";
    return "'" +
           sourceText(clang::CharSourceRange::getTokenRange(e.getSourceRange()),
                      ast.getSourceManager(), ast.getLangOpts())
               .str() +
           "'";
  }

  /// The call operator of `record`, a class of the program, or its lambda's.
  static const clang::FunctionDecl *
  callOperator(const clang::CXXRecordDecl *record) {
    if (record == nullptr || !record->hasDefinition())
      return nullptr;
    if (record->isLambda())
      return record->getLambdaCallOperator();
    for (const clang::CXXMethodDecl *method : record->methods())
      if (method->getOverloadedOperator() == clang::OO_Call)
        return method;
    return nullptr;
  }

  /// `argument`, a callable, is put in an object of `holder`, whose callers do
  /// not see what it keeps.
  void erased(const clang::Expr &argument, clang::QualType holder) {
    const auto hidden = [&](const std::string &what, unsigned index,
                            const std::string &instead) {
      error(argument.getExprLoc(), rule::Escape,
            what + " keeps its parameter " + std::to_string(index + 1) +
                ", and nothing that calls it through '" +
                holder.getNonReferenceType()
                    .getUnqualifiedType()
                    .getCanonicalType()
                    .getAsString(ast.getPrintingPolicy()) +
                "' sees that",
            !instead.empty()
                ? instead
                : "let it keep a copy or an index; or take the callable as a "
                  "template parameter ('template <class F> void each(F &&f)') "
                  "or as a function pointer whose type says WEAVEC_ESCAPES");
    };
    const clang::CXXRecordDecl *record =
        argument.getType().getNonReferenceType()->getAsCXXRecordDecl();
    if (record == nullptr) {
      eachFunction(argument, [&](const clang::Expr &each) {
        if (const auto kept = keptOf(each);
            !kept.empty() && !said.contains(&each)) {
          hidden(spelled(each), kept.front(),
                 byValue(functionOf(each), kept.front()));
          said.insert(&each);
        }
      });
      return;
    }
    const clang::FunctionDecl *function =
        isLibrary(*record) ? nullptr : callOperator(record);
    if (function == nullptr)
      return;
    if (const auto kept = keptBy(*function); !kept.empty())
      hidden(record->isLambda() ? "the lambda" : "the callable", kept.front(),
             byValue(function, kept.front()));
  }

  /// A call of the library that puts a callable in what hides it.
  void libraryCall(const clang::CallExpr &call,
                   const clang::FunctionDecl &callee) {
    clang::QualType holder;
    const auto hides = [&](clang::QualType type) {
      const clang::CXXRecordDecl *record =
          type.getNonReferenceType()->getAsCXXRecordDecl();
      if (record == nullptr || !isLibrary(*record) || !holder.isNull())
        return;
      // (`std::bind_front(f, x)`)
      if (kinds.erased(type) ||
          (record->hasDefinition() && callOperator(record) != nullptr))
        holder = type;
    };
    hides(call.getType());
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call))
      hides(member->getObjectType());
    for (const clang::Expr *argument : call.arguments())
      hides(argument->getType());
    if (holder.isNull() || callee.getOverloadedOperator() == clang::OO_Call)
      return;
    for (const clang::Expr *argument : call.arguments())
      erased(*argument, holder);
  }
};

/// §4: the rules of single expressions, over one safe function's body and
/// the lambdas in it.
class CxxRules final : public CodeVisitor<CxxRules> {
public:
  CxxRules(clang::ASTContext &ast, CxxKinds &kinds, const RuleReport &report)
      : ast(ast), kinds(kinds), report(report),
        sources(ast.getSourceManager()) {}

  void run(const clang::FunctionDecl &function) {
    body = function.getBody();
    // (A template's parameter of type `T` says what it says of the types that
    // the annotation is for.)
    const clang::FunctionDecl *pattern =
        function.getTemplateInstantiationPattern();
    for (unsigned i = 0; i < function.getNumParams(); ++i)
      if (const clang::ParmVarDecl *parameter = function.getParamDecl(i);
          pattern == nullptr || i >= pattern->getNumParams() ||
          !pattern->getParamDecl(i)->getType()->isDependentType() ||
          parameter->getType()->isPointerType())
        checkAnnotations(parameter->getType(), parameter->getLocation());
    // RFC 0046 §8: every declaration says the same.
    for (const clang::FunctionDecl *other : function.redecls())
      for (unsigned i = 0;
           i < other->getNumParams() && i < function.getNumParams(); ++i)
        if (hasAnnotation(annotationsOf(other->getParamDecl(i)->getType(), ast),
                          SendsAnnotation) !=
            hasAnnotation(
                annotationsOf(function.getParamDecl(i)->getType(), ast),
                SendsAnnotation)) {
          error(other->getParamDecl(i)->getLocation(), rule::BadAnnotation,
                "the declarations of '" + function.getNameAsString() +
                    "' disagree on WEAVEC_SENDS",
                "write WEAVEC_SENDS on the parameter in every declaration");
          break;
        }
    checkAnnotations(function.getReturnType(), function.getLocation());
    KeepersGiven keepers = keepersGiven();
    keepers.returns(function.getReturnType());
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
      for (const clang::CXXCtorInitializer *initializer : constructor->inits())
        if (initializer->isWritten()) {
          if (const clang::FieldDecl *member = initializer->getAnyMember())
            keepers.given(member->getType(), member, initializer->getInit());
          keepers.TraverseStmt(initializer->getInit());
        }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    keepers.TraverseStmt(const_cast<clang::Stmt *>(body));
    // A constructor's member initializers are its code too.
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
      for (const clang::CXXCtorInitializer *initializer : constructor->inits())
        if (initializer->isWritten())
          TraverseStmt(initializer->getInit());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    TraverseStmt(const_cast<clang::Stmt *>(function.getBody()));
  }

  /// A member's default initializer, which every constructor that does not
  /// name the member runs.
  void run(clang::Expr &initializer) {
    body = nullptr;
    TraverseStmt(&initializer);
  }
  void run(const clang::FieldDecl &field) {
    body = nullptr;
    if (!field.hasInClassInitializer())
      return;
    TraverseStmt(field.getInClassInitializer());
    KeepersGiven keepers = keepersGiven();
    keepers.given(field.getType(), &field, field.getInClassInitializer());
    keepers.TraverseStmt(field.getInClassInitializer());
  }
  /// RFC 0069 §4: the initializer of a global.
  void runGlobal(clang::VarDecl &variable) {
    KeepersGiven keepers = keepersGiven();
    keepers.given(variable.getType(), &variable, variable.getInit());
    keepers.TraverseStmt(variable.getInit());
  }

  // RecursiveASTVisitor's names.
  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitCXXNewExpr(clang::CXXNewExpr *expression) {
    if (ownedAtOnce(*expression))
      return true;
    error(expression->getBeginLoc(), rule::RawOwner,
          "'new' makes a block no object owns",
          expression->isArray()
              ? "a 'std::vector' or 'std::make_unique<T[]>(n)' owns an array"
              : "'std::make_unique<T>(...)' returns its owner");
    return true;
  }

  bool VisitCXXDeleteExpr(clang::CXXDeleteExpr *expression) {
    error(expression->getBeginLoc(), rule::RawOwner,
          "'delete' releases a block by hand",
          "let the object that owns the block release it: a "
          "'std::unique_ptr', a container, a member");
    return true;
  }

  bool VisitCXXMemberCallExpr(clang::CXXMemberCallExpr *call) {
    const clang::CXXMethodDecl *method = call->getMethodDecl();
    if (method == nullptr)
      return true;
    if (llvm::isa<clang::CXXDestructorDecl>(method)) {
      error(call->getExprLoc(), rule::RawOwner,
            "a destructor is called by hand",
            "an object is destroyed when its owner is: 'reset()' a "
            "'std::optional' or a 'std::unique_ptr' instead");
      return true;
    }
    if (!llvm::isa<clang::CXXConversionDecl>(method) &&
        method->getOverloadedOperator() == clang::OO_None)
      usesHandle(*call, *method);
    // A member function of a library owner that is not const, has no const
    // twin and returns a raw pointer hands its block away (`release()`).
    const clang::QualType result = method->getReturnType();
    if (CxxKinds::libraryOwner(method->getParent()) && !method->isConst() &&
        !method->isStatic() && result->isPointerType() &&
        !result->isFunctionPointerType() && !kinds.accessor(*method) &&
        !handedOver.contains(call))
      error(call->getExprLoc(), rule::RawOwner,
            "'" + method->getNameAsString() +
                "' takes a block away from the object that owns it",
            "move the owner itself ('std::move(p)') to where the block "
            "should go, or call '" +
                method->getNameAsString() +
                "' in the argument of the function that releases it: "
                "'f(p.release())'");
    return true;
  }

  /// RFC 0073 §6: what a handle names may have been destroyed.
  void usesHandle(const clang::CallExpr &call,
                  const clang::CXXMethodDecl &method) {
    if (CxxKinds::tableIs(ast.getCanonicalTagType(method.getParent()),
                          "coroutine"))
      error(call.getExprLoc(), rule::RawOwner,
            "'" + method.getNameAsString() +
                "' uses a coroutine by its handle, which does not own it",
            "nothing says that the coroutine was not destroyed: let the object "
            "that owns it run it ('co_await', the loop of a "
            "'weavec::generator'); a class that keeps handles is "
            "WEAVEC_GUARDED");
  }

  bool VisitCXXConstructExpr(clang::CXXConstructExpr *construct) {
    const clang::CXXConstructorDecl *constructor = construct->getConstructor();
    const clang::CXXRecordDecl *record = constructor->getParent();
    if (construct->getNumArgs() != 0)
      constView(construct->getType(), construct->getArg(0),
                construct->getExprLoc());
    if (constructor->isCopyConstructor())
      copied(construct->getType(), construct->getExprLoc());
    if (construct->getNumArgs() == 0 || constructor->getNumParams() == 0 ||
        !isLibrary(*record))
      return true;
    const clang::Expr *first = construct->getArg(0)->IgnoreParenImpCasts();
    const clang::QualType given = first->getType();
    if (!given->isPointerType() || given->isFunctionPointerType() ||
        llvm::isa<clang::StringLiteral, clang::CXXNullPtrLiteralExpr>(first))
      return true;
    const auto written = static_cast<unsigned>(
        llvm::count_if(construct->arguments(), [](const clang::Expr *argument) {
          return !llvm::isa<clang::CXXDefaultArgExpr>(argument);
        }));
    const clang::QualType second =
        written > 1 ? construct->getArg(1)->getType() : clang::QualType();
    // A smart pointer made from a raw pointer (and perhaps a deleter); a
    // container or a string copies what it is given. RFC 0047 §4: but for a
    // block `new` makes in the same expression.
    if (smartPointer(*record) && !kinds.viewClass(record) &&
        !given->getPointeeType().isConstQualified() &&
        (written == 1 ||
         !(second->isPointerType() || second->isIntegerType())) &&
        constructor->getParamDecl(0)->getType()->isPointerType() &&
        !llvm::isa<clang::CXXNewExpr>(first) &&
        !(closedByOwner(*record, written) && givesHandle(*first)))
      error(construct->getExprLoc(), rule::RawOwner,
            "a raw pointer is handed to '" + record->getNameAsString() +
                "' to own",
            closedByOwner(*record, written)
                ? "open it where its owner is made, in one expression: "
                  "'std::unique_ptr<FILE, Closer> f(std::fopen(…));'"
                : "make the block with its owner: 'std::make_unique', "
                  "'std::make_shared'");
    return true;
  }

  /// RFC 0044 amendment 22: whether the smart pointer `record`, made with
  /// `written` arguments, has a deleter of the program's.
  [[nodiscard]] static bool closedByOwner(const clang::CXXRecordDecl &record,
                                          unsigned written) {
    if (written > 1)
      return true;
    const auto *made =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    if (made == nullptr || made->getTemplateArgs().size() < 2 ||
        made->getTemplateArgs()[1].getKind() != clang::TemplateArgument::Type)
      return false;
    const clang::CXXRecordDecl *deleter =
        made->getTemplateArgs()[1].getAsType()->getAsCXXRecordDecl();
    return deleter != nullptr && !isLibrary(*deleter);
  }
  /// Whether `given` is a call of C code whose result the caller owns, and
  /// `delete` does not release (`fopen`, a function declared
  /// `WEAVEC_OWNED`).
  [[nodiscard]] bool givesHandle(const clang::Expr &given) const {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(&given);
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr || callee->getIdentifier() == nullptr)
      return false;
    if (callee->isExternC() &&
        hasAnnotation(annotationsOf(callee->getReturnType(), ast),
                      OwnedAnnotation))
      return true;
    const auto row = libraryRowOf(*callee, call->getNumArgs());
    return row && row->entry->owned && !row->entry->releaser().empty();
  }

  /// `fclose(p.release())`: the block goes from its owner to the function that
  /// releases it. `fclose(p.get())` releases what `p` releases too.
  void closes(const clang::CallExpr &call, const clang::FunctionDecl &callee) {
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(
          call.getArg(i)->IgnoreParenImpCasts());
      if (member == nullptr ||
          !releasesHandle(callee, i, call.getNumArgs(), ast))
        continue;
      const clang::CXXMethodDecl *method = member->getMethodDecl();
      if (method == nullptr || !CxxKinds::libraryOwner(method->getParent()))
        continue;
      if (method->isConst())
        error(member->getExprLoc(), rule::RawOwner,
              "'" + call.getDirectCallee()->getNameAsString() +
                  "' releases what another object owns and releases too",
              "take it from its owner: 'release()'; or let the owner go");
      else
        handedOver.insert(member);
    }
  }

  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr || callee->getIdentifier() == nullptr)
      return true;
    // (What a header says of a function that another file defines. One that a
    // C file defines may say what is Safe C's.)
    if (callee->getDefinition() == nullptr && !isLibrary(*callee) &&
        !callee->isExternC() &&
        declared.insert(callee->getCanonicalDecl()).second)
      for (const clang::ParmVarDecl *parameter : callee->parameters())
        checkAnnotations(parameter->getType(), parameter->getLocation());
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(callee);
        method != nullptr && method->isStatic())
      usesHandle(*call, *method);
    aliasedInPlace(*call, *callee);
    copiesGiven(*call, *callee);
    if (callee->hasAttr<clang::ReturnsTwiceAttr>()) {
      error(call->getExprLoc(), rule::NotModeled,
            "'" + callee->getNameAsString() +
                "' returns twice, which the rules do not follow",
            "use an exception or a return value", /*expanded=*/true);
      return true;
    }
    if (callee->getBuiltinID() == clang::Builtin::BI__builtin_launder) {
      error(call->getExprLoc(), rule::PointerCast,
            "'std::launder' makes a pointer to an object the rules did "
            "not see created",
            "use the object through the name or the owner that made it");
      return true;
    }
    // RFC 0045 amendment 31: no bound of the array ends before the counts.
    if (const auto *made =
            llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                call->getType()->getAsCXXRecordDecl());
        made != nullptr && made->getTemplateArgs().size() != 0 &&
        made->getTemplateArgs()[0].getKind() == clang::TemplateArgument::Type &&
        made->getTemplateArgs()[0].getAsType()->isIncompleteArrayType() &&
        isLibrary(*callee) &&
        core::LibrarySpec::shipped().functionIs(
            CxxKinds::qualifiedName(*callee), "counts")) {
      error(call->getExprLoc(), rule::NotModeled,
            "'std::" + callee->getNameAsString() +
                "' keeps the counts in the block of the array, where an index "
                "past its end finds them",
            "make the array with 'std::make_unique', which a "
            "'std::shared_ptr' of the array takes, or share a 'std::vector'");
      return true;
    }
    // RFC 0046 §9: an algorithm given a parallel execution policy runs its
    // callable on several threads at once.
    if (kinds.threadRules && isLibrary(*callee))
      for (const clang::Expr *given : call->arguments())
        if (CxxKinds::tableIs(given->getType(), "spawns")) {
          error(call->getExprLoc(), rule::NotModeled,
                "'" + callee->getNameAsString() +
                    "' with a parallel execution policy runs its callable on "
                    "several threads at once",
                "use the sequential form, or start threads that each own "
                "their part and collect the results");
          return true;
        }
    closes(*call, *callee);
    if (!callee->isExternC() && !callee->isInStdNamespace() &&
        !isLibrary(*callee))
      return true;
    const auto match = libraryRowOf(*callee, call->getNumArgs());
    if (!match.has_value())
      return true;
    const core::LibraryEntry &row = *match->entry;
    if (kinds.threadRules && row.spawns) {
      error(call->getExprLoc(), rule::NotModeled,
            "'" + callee->getNameAsString() +
                "' starts a thread with a 'void *' the rules cannot follow",
            "start it with 'std::jthread', whose callable the rules check",
            /*expanded=*/true);
      return true;
    }
    // (One that nothing takes the place of, the program asks about.)
    if (kinds.threadRules && row.unshared && !row.unsharedForm.empty()) {
      error(call->getExprLoc(), rule::ThreadShare,
            "'" + callee->getNameAsString() +
                "' keeps state of its own that every thread shares",
            "use '" + row.unsharedForm + "'",
            /*expanded=*/true);
      return true;
    }
    // (`newlocale(mask, "", nullptr)` is given none.)
    bool releases = false;
    for (unsigned i = 0; i < call->getNumArgs() && !releases; ++i) {
      const int index = match->rowArgument(i);
      const core::LibraryParam *parameter =
          index < 0 ? nullptr : row.param(static_cast<unsigned>(index));
      releases = parameter != nullptr &&
                 parameter->effect != core::LibraryParam::Effect::Borrow &&
                 !parameter->handle &&
                 call->getArg(i)->isNullPointerConstant(
                     ast, clang::Expr::NPC_ValueDependentIsNotNull) ==
                     clang::Expr::NPCK_NotNull;
    }
    if ((row.owned && row.releasedBy.empty()) || releases) {
      error(call->getExprLoc(), rule::RawOwner,
            "'" + callee->getNameAsString() +
                (releases ? "' releases a block by hand"
                          : "' returns a block no object owns"),
            "use a container, a 'std::string' or 'std::make_unique'; wrap a "
            "C library's allocation in a WEAVEC_GUARDED class that owns it");
      return true;
    }
    // The bytes of an object that is not trivially copyable.
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      const int index = match->rowArgument(i);
      const core::LibraryParam *parameter =
          index < 0 ? nullptr : row.param(static_cast<unsigned>(index));
      if (parameter == nullptr ||
          parameter->type != core::LibraryParam::Type::Pointer ||
          !parameter->bytes.has_value())
        continue;
      const clang::QualType given =
          call->getArg(i)->IgnoreParenImpCasts()->getType();
      const clang::QualType target =
          given->isPointerType() ? given->getPointeeType() : clang::QualType();
      if (target.isNull() || !target->isRecordType() ||
          target.isTriviallyCopyableType(ast))
        continue;
      error(call->getArg(i)->getExprLoc(), rule::PointerBytes,
            "'" + callee->getNameAsString() +
                "' reads or writes the bytes "
                "of a '" +
                shownType(target, ast) + "', which is not trivially copyable",
            "copy, assign or compare the object itself");
      break;
    }
    return true;
  }

  bool VisitCXXOperatorCallExpr(clang::CXXOperatorCallExpr *call) {
    if (const auto *called = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(
            call->getDirectCallee());
        called != nullptr && call->getOperator() == clang::OO_Call)
      usesHandle(*call, *called);
    if (call->getOperator() == clang::OO_Equal && call->getNumArgs() == 2)
      constView(call->getArg(0)->getType(), call->getArg(1),
                call->getOperatorLoc());
    if (const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(
            call->getDirectCallee());
        method != nullptr && method->isCopyAssignmentOperator() &&
        (!method->isUserProvided() || isLibrary(*method)))
      copied(call->getArg(0)->getType(), call->getOperatorLoc());
    return true;
  }

  /// A function of the library that makes an object, or an element, from the
  /// one of its type it is given by name copies that.
  void copiesGiven(const clang::CallExpr &call,
                   const clang::FunctionDecl &callee) {
    if (!isLibrary(callee))
      return;
    const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call);
    const clang::TemplateArgumentList *made = nullptr;
    if (member != nullptr && member->getMethodDecl() != nullptr) {
      const clang::QualType object = member->getObjectType();
      if (const auto *container =
              llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                  object->getAsCXXRecordDecl());
          container != nullptr &&
          (CxxKinds::memberIs(*member->getMethodDecl(), object, "takes") ||
           CxxKinds::memberIs(*member->getMethodDecl(), object, "makes")))
        made = &container->getTemplateArgs();
    } else if (core::LibrarySpec::shipped().functionIs(
                   CxxKinds::qualifiedName(callee), "makes")) {
      made = callee.getTemplateSpecializationArgs();
    }
    if (made == nullptr)
      return;
    for (const clang::Expr *given : call.arguments())
      if (given->isLValue() &&
          llvm::any_of(
              made->asArray(), [&](const clang::TemplateArgument &argument) {
                return argument.getKind() == clang::TemplateArgument::Type &&
                       clang::ASTContext::hasSameUnqualifiedType(
                           argument.getAsType(), given->getType());
              }))
        copied(given->getType(), given->getExprLoc());
  }

  /// RFC 0053, amendment 86: a copy at `at` of an object of `type` that may
  /// keep iterators into its own lists.
  void copied(clang::QualType type, clang::SourceLocation at) {
    const clang::CXXRecordDecl *record =
        kinds.copiesLinks(type.getNonReferenceType());
    if (record == nullptr)
      return;
    const std::string name = record->getNameAsString();
    error(at, rule::Escape,
          "the copy of a '" + name +
              "' keeps iterators into the one it is copied from",
          "move it, or pass it by reference; or write a copy constructor and "
          "an assignment that find the iterators again in the copy");
  }

  /// §4: a global of the unit that safe code names, defined elsewhere.
  /// RFC 0047, amendment 24: an object of an aliased class, whose address
  /// anything may keep, is taken out of storage that changes type in place.
  void aliasedInPlace(const clang::CallExpr &call,
                      const clang::FunctionDecl &callee) {
    if (!isLibrary(callee))
      return;
    const auto refuse = [&](const clang::Expr &holder,
                            const clang::CXXRecordDecl &held) {
      const std::string name = held.getNameAsString();
      error(call.getExprLoc(), rule::Escape,
            "a '" + shownType(holder.getType().getNonReferenceType(), ast) +
                "' holds a '" + name +
                "', whose class is WEAVEC_ALIASED, where contents change type "
                "in place",
            "others may keep a pointer to it: hold it by a pointer, a "
            "'std::unique_ptr<" +
                name + ">'");
    };
    const clang::QualType result = callee.getReturnType();
    const clang::CXXRecordDecl *given =
        CxxKinds::pointerLike(result)
            ? result->getPointeeType()->getAsCXXRecordDecl()
            : nullptr;
    const auto look = [&](const clang::Expr *holder) {
      if (holder == nullptr)
        return false;
      clang::QualType type = holder->getType();
      if (type->isPointerType())
        type = type->getPointeeType();
      const clang::CXXRecordDecl *held = kinds.aliasedAlternative(type);
      if (held == nullptr && CxxKinds::aliased(given) && kinds.erased(type) &&
          !CxxKinds::anyCallable(type))
        held = given;
      if (held != nullptr)
        refuse(*holder, *held);
      return held != nullptr;
    };
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call);
        member != nullptr && look(member->getImplicitObjectArgument()))
      return;
    static_cast<void>(llvm::any_of(call.arguments(), look));
  }

  bool VisitDeclRefExpr(clang::DeclRefExpr *named) {
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        variable != nullptr && kinds.threadRules &&
        variable->getDefinition() == nullptr &&
        !hasAnnotate(*variable, GuardedAnnotation))
      global(*variable, named->getLocation());
    // (`&Value::object`, by which it would be read from any of them.)
    if (const auto *field = llvm::dyn_cast<clang::FieldDecl>(named->getDecl());
        field != nullptr && field->getParent()->isUnion() &&
        (holdsPointer(field->getType()) ||
         kinds.holdsOwners(field->getType()) || kinds.view(field->getType())))
      error(named->getLocation(), rule::UnionPointer,
            "a pointer to the union member '" + field->getNameAsString() +
                "' would read another member's bytes as a pointer",
            untaggedNote(*field->getParent(), ast, ""));
    return true;
  }

  bool VisitOMPExecutableDirective(clang::OMPExecutableDirective *directive) {
    return notModeled(directive->getBeginLoc(), "an OpenMP directive",
                      "start threads with 'std::jthread', which the rules "
                      "check");
  }

  bool VisitCastExpr(clang::CastExpr *cast) {
    const clang::QualType to = cast->getType();
    const clang::QualType from = cast->getSubExpr()->getType();
    switch (cast->getCastKind()) {
    case clang::CK_IntegralToPointer:
      if (onlyCompared(*cast, ast))
        return true;
      error(cast->getExprLoc(), rule::IntToPointer,
            "an integer cannot become a pointer in a safe function",
            "keep the pointer itself rather than its address as an integer");
      return true;
    case clang::CK_BaseToDerived:
      // RFC 0054 §2.2: a downcast is checked where it is made.
      if (llvm::isa<clang::ExplicitCastExpr>(cast) &&
          !checkedConversion(*cast, ast))
        castError(cast->getExprLoc(),
                  "a base is converted to a derived class without a check",
                  "'dynamic_cast' checks the object's type; a 'std::variant' "
                  "names the alternatives");
      else
        checkDowncast(*cast);
      return true;
    case clang::CK_BitCast:
    case clang::CK_LValueBitCast:
      if (llvm::isa<clang::ExplicitCastExpr>(cast) &&
          (to->isPointerType() || cast->isGLValue()) &&
          !byteView(from, to, cast->isGLValue()) &&
          !countedArgument(*cast, from, to) && !checkedConversion(*cast, ast))
        castError(cast->getExprLoc(),
                  "a pointer is converted to a pointer to another type",
                  "use the object through its own type; 'std::variant' and "
                  "'dynamic_cast' are the checked conversions");
      return true;
    case clang::CK_NoOp:
      if (llvm::isa<clang::CXXConstCastExpr>(cast) ||
          (llvm::isa<clang::CStyleCastExpr, clang::CXXFunctionalCastExpr>(
               cast) &&
           (to->isPointerType() || to->isReferenceType() ||
            cast->isGLValue()) &&
           dropsConst(from, to, cast->isGLValue())))
        castError(cast->getExprLoc(), "a cast removes 'const'",
                  "take the object as non-'const' where it is changed");
      return true;
    default:
      if (llvm::isa<clang::CXXReinterpretCastExpr>(cast) &&
          (cast->getCastKind() != clang::CK_NoOp ||
           !byteView(from, to, cast->isGLValue())))
        castError(cast->getExprLoc(),
                  "'reinterpret_cast' reads an object as another type",
                  "use the object through its own type, or 'std::bit_cast' for "
                  "values that hold no pointer");
      return true;
    }
  }

  bool VisitBuiltinBitCastExpr(clang::BuiltinBitCastExpr *cast) {
    if (holdsPointer(cast->getType()) ||
        holdsPointer(cast->getSubExpr()->getType()))
      castError(cast->getExprLoc(), "'std::bit_cast' makes or reads a pointer",
                "convert values that hold no pointer");
    return true;
  }

  /// `member = …`, which reads nothing of it, and whose own value is not taken
  /// as a reference to it.
  [[nodiscard]] bool isStored(const clang::MemberExpr &member) const {
    const auto parent = [&](const clang::Expr &of) {
      const auto parents = ast.getParents(of);
      return parents.empty() ? clang::DynTypedNode() : parents[0];
    };
    const clang::Expr *store = &member;
    while (const auto *paren = parent(*store).get<clang::ParenExpr>())
      store = paren;
    const clang::DynTypedNode by = parent(*store);
    if (const auto *op = by.get<clang::BinaryOperator>();
        op != nullptr && op->getOpcode() == clang::BO_Assign &&
        op->getLHS() == store)
      store = op;
    else if (const auto *call = by.get<clang::CXXOperatorCallExpr>();
             call != nullptr && call->getOperator() == clang::OO_Equal &&
             call->getArg(0) == store &&
             llvm::isa_and_nonnull<clang::CXXMethodDecl>(
                 call->getDirectCallee()) &&
             llvm::cast<clang::CXXMethodDecl>(call->getDirectCallee())
                 ->isTrivial())
      store = call;
    else
      return false;
    while (const auto *around = parent(*store).get<clang::Expr>()) {
      if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(around))
        return cast->getCastKind() == clang::CK_LValueToRValue ||
               cast->getCastKind() == clang::CK_ToVoid;
      if (const auto *comma = llvm::dyn_cast<clang::BinaryOperator>(around);
          comma != nullptr && comma->getOpcode() == clang::BO_Comma &&
          comma->getLHS() == store)
        return true;
      if (!llvm::isa<clang::ParenExpr, clang::ExprWithCleanups>(around))
        return false;
      store = around;
    }
    // (Alone in its statement; a reference would be initialized or returned.)
    const auto *statement = parent(*store).get<clang::Stmt>();
    return statement != nullptr && !llvm::isa<clang::ReturnStmt>(statement);
  }

  bool VisitMemberExpr(clang::MemberExpr *member) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr || !field->getParent()->isUnion())
      return true;
    // RFC 0054 §3.1: a tagged union of members that the bytes hold alone
    // (none with a destructor) is read under its tag's check.
    if (taggedMember(*member) &&
        llvm::none_of(field->getParent()->fields(),
                      [&](const clang::FieldDecl *other) {
                        // (A raw pointer member is a reference, RFC 0044
                        // §8: checked where it is used.)
                        return kinds.holdsOwners(other->getType()) ||
                               (kinds.view(other->getType()) &&
                                !other->getType()->isPointerType());
                      }))
      return true;
    // RFC 0054, amendment 38: with no tag, only its pointers are not read.
    const auto pointers = [&](const clang::FieldDecl *each) {
      return holdsPointer(each->getType()) ||
             kinds.holdsOwners(each->getType()) || kinds.view(each->getType());
    };
    if (!taggedMember(*member) && untaggedUnion(*field->getParent())) {
      if (pointers(field) && !isStored(*member))
        error(member->getMemberLoc(), rule::UnionPointer,
              "reading union member '" + field->getNameAsString() +
                  "' may reinterpret another member's bytes as a pointer",
              untaggedNote(*field->getParent(), ast, ""));
      return true;
    }
    for (const clang::FieldDecl *other : field->getParent()->fields())
      if (pointers(other)) {
        error(member->getMemberLoc(), rule::UnionPointer,
              "union member '" + field->getNameAsString() +
                  "' shares its bytes with '" + other->getNameAsString() +
                  "', which holds a pointer or an owner",
              "'std::variant' keeps which alternative is live and checks "
              "it");
        break;
      }
    return true;
  }

  bool VisitVAArgExpr(clang::VAArgExpr *expression) {
    error(expression->getBeginLoc(), rule::Variadic,
          "a safe function cannot read its variadic arguments",
          "take a parameter pack, a 'std::initializer_list' or a "
          "'std::span'",
          /*expanded=*/true);
    return true;
  }

  bool VisitGCCAsmStmt(clang::GCCAsmStmt *statement) {
    error(statement->getBeginLoc(), rule::NoAsm,
          "inline assembly cannot be in a safe function",
          "move it into a WEAVEC_GUARDED helper function");
    return true;
  }

  bool VisitGotoStmt(clang::GotoStmt *statement) {
    return notModeled(statement->getBeginLoc(), "'goto'",
                      "use a loop, a function or a scope that ends");
  }
  bool VisitIndirectGotoStmt(clang::IndirectGotoStmt *statement) {
    return notModeled(statement->getBeginLoc(), "a computed 'goto'",
                      "use a 'switch' or a table of functions");
  }
  bool VisitStmtExpr(clang::StmtExpr *expression) {
    return notModeled(expression->getBeginLoc(), "a statement expression",
                      "use a lambda called in place");
  }

  bool VisitAttributedStmt(clang::AttributedStmt *statement) {
    for (const clang::Attr *attribute : statement->getAttrs())
      if (const auto *annotate = llvm::dyn_cast<clang::AnnotateAttr>(attribute);
          annotate != nullptr && annotate->getAnnotation() == UnsafeAnnotation)
        error(statement->getBeginLoc(), rule::UnsafeBlock,
              "a WEAVEC_UNSAFE block cannot be inside a safe function",
              "move the block into a WEAVEC_GUARDED or WEAVEC_UNSAFE "
              "function that the safe one calls",
              /*expanded=*/true);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  clang::ASTContext &ast;
  CxxKinds &kinds;
  /// The calls of `release()` whose block another call releases (`closes`).
  llvm::SmallPtrSet<const clang::CXXMemberCallExpr *, 2> handedOver;
  const RuleReport &report;
  const clang::SourceManager &sources;

  /// `expanded`: the construct is a library macro's own (`va_start`,
  /// WEAVEC_UNSAFE), reported where the function wrote the macro.
  [[nodiscard]] KeepersGiven keepersGiven() {
    return {ast, kinds,
            [this](clang::SourceLocation at, llvm::StringRef id,
                   const std::string &message,
                   const std::string &fix) { error(at, id, message, fix); }};
  }

  void error(clang::SourceLocation at, llvm::StringRef id,
             const std::string &message, const std::string &fix,
             bool expanded = false) {
    if (expanded)
      at = sources.getExpansionLoc(at);
    // What a system header's macro expands to is otherwise the library's.
    if (at.isInvalid() ||
        sources.isInSystemHeader(sources.getSpellingLoc(at)) ||
        (!expanded && sources.isInSystemMacro(at)))
      return;
    report(at, id, message, at, fix);
  }

  /// RFC 0046 §2: a `std::shared_ptr<const T>` made from a
  /// `std::shared_ptr<T>` leaves a handle that can still change the object.
  void constView(clang::QualType to, const clang::Expr *from,
                 clang::SourceLocation at) {
    if (!kinds.threadRules)
      return;
    const auto pointee = [](clang::QualType type) {
      const auto *specialization =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
              type.getNonReferenceType()->getAsCXXRecordDecl());
      return specialization == nullptr || !CxxKinds::shared(specialization) ||
                     specialization->getTemplateArgs().size() == 0 ||
                     specialization->getTemplateArgs()[0].getKind() !=
                         clang::TemplateArgument::Type
                 ? clang::QualType()
                 : specialization->getTemplateArgs()[0].getAsType();
    };
    const clang::QualType target = pointee(to);
    const clang::QualType source = pointee(from->getType());
    if (target.isNull() || source.isNull() || !target.isConstQualified() ||
        source.isConstQualified() || fresh(from))
      return;
    const CxxKinds::Relying noted(kinds, at);
    if (kinds.shareableBehind(source))
      return;
    // (`return eval(*body, scope);`, of what was made and filled here.)
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(from->IgnoreParenImpCasts());
    const auto *local = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    std::string fix = "make it with 'std::make_shared<const T>(...)', so that "
                      "no holder can write what other threads read";
    if (local != nullptr && madeHere(*local)) {
      const std::string name = local->getNameAsString();
      fix = "once '" + name +
            "' is filled, give it up: 'std::shared_ptr<const " +
            shownType(source, ast) + "> shared = std::move(" + name +
            ");', and use 'shared' from there on";
      if (onlyDereferenced(*local, named) && lastUse(*local, *named)) {
        Want wanted;
        wanted.kind = Want::Kind::Write;
        wanted.declaration = local;
        wanted.level = "certain";
        wanted.aspect = "argument";
        wanted.fact = "std::move";
        wanted.header = "utility";
        wanted.insertions.emplace_back(named->getBeginLoc(), "std::move(");
        wanted.insertions.emplace_back(
            clang::Lexer::getLocForEndOfToken(named->getEndLoc(), 0,
                                              ast.getSourceManager(),
                                              ast.getLangOpts()),
            ")");
        wanted.description = "write 'std::move(" + name + ")': '" + name +
                             "' is the only holder of what it made, and gives "
                             "it up here";
        kinds.want(at, std::move(wanted));
      }
    }
    error(at, rule::ThreadShare,
          "a 'std::shared_ptr<const " + shownType(source, ast) +
              ">' is made from one that can still change the object",
          fix);
  }

  /// Amendment: a handle no other handle shares: what a library function
  /// the table calls `fresh` returns (`std::make_shared<T>`), or a local
  /// made so, moved, and otherwise only dereferenced.
  [[nodiscard]] bool fresh(const clang::Expr *from) {
    // (`return made;`, which moves it.)
    if (const clang::DeclRefExpr *returned = movedByReturn(from)) {
      const auto *local = llvm::dyn_cast<clang::VarDecl>(returned->getDecl());
      return local != nullptr && madeHere(*local) &&
             onlyDereferenced(*local, returned);
    }
    from = from->IgnoreImplicit();
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(from)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee != nullptr && call->isCallToStdMove()) {
        const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
            call->getArg(0)->IgnoreParenImpCasts());
        const auto *local =
            named == nullptr ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        return local != nullptr && madeHere(*local) &&
               onlyDereferenced(*local, named);
      }
      return callee != nullptr && isLibrary(*callee) &&
             core::LibrarySpec::shipped().functionIs(
                 CxxKinds::qualifiedName(*callee), "fresh");
    }
    return false;
  }

  /// The local that a `return` moves, whose use `from` is.
  [[nodiscard]] static const clang::DeclRefExpr *
  movedByReturn(const clang::Stmt *from) {
    const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(from);
    return cast == nullptr || !cast->isXValue()
               ? nullptr
               : llvm::dyn_cast<clang::DeclRefExpr>(
                     cast->getSubExpr()->IgnoreParens());
  }

  /// `local`, a handle, was made by a function that returns the only one.
  [[nodiscard]] bool madeHere(const clang::VarDecl &local) {
    return local.hasLocalStorage() && !llvm::isa<clang::ParmVarDecl>(local) &&
           local.getInit() != nullptr && fresh(local.getInit());
  }

  /// `use` is the last of `local` in the source, and in no loop that `local`
  /// is declared before.
  [[nodiscard]] bool lastUse(const clang::VarDecl &local,
                             const clang::DeclRefExpr &use) const {
    bool last = true;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr || !last)
        return;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          named != nullptr && named->getDecl() == &local)
        last = !sources.isBeforeInTranslationUnit(use.getLocation(),
                                                  named->getLocation());
      else if (llvm::isa<clang::WhileStmt, clang::DoStmt, clang::ForStmt,
                         clang::CXXForRangeStmt>(statement))
        last =
            !sources.isPointWithin(use.getLocation(), statement->getBeginLoc(),
                                   statement->getEndLoc()) ||
            sources.isPointWithin(local.getLocation(), statement->getBeginLoc(),
                                  statement->getEndLoc());
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(body, visit);
    return last;
  }

  /// Every use of `local` but `moved` is `*local` or `local->`, or gives it up
  /// as the function returns.
  [[nodiscard]] bool onlyDereferenced(const clang::VarDecl &local,
                                      const clang::DeclRefExpr *moved) {
    bool only = true;
    const auto visit = [&](const clang::Stmt *statement, const clang::Stmt *up,
                           const auto &self) -> void {
      if (statement == nullptr || !only)
        return;
      if (movedByReturn(statement) != nullptr)
        return;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          named != nullptr && named != moved && named->getDecl() == &local) {
        const auto *operation =
            llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(up);
        only = operation != nullptr &&
               (operation->getOperator() == clang::OO_Arrow ||
                operation->getOperator() == clang::OO_Star);
      }
      for (const clang::Stmt *child : statement->children())
        self(child,
             llvm::isa<clang::ImplicitCastExpr, clang::ParenExpr>(statement)
                 ? up
                 : statement,
             self);
    };
    visit(body, nullptr, visit);
    return only;
  }
  const clang::Stmt *body = nullptr;

public:
  /// §4: a variable with static storage that is not `thread_local` is
  /// immutable or of shareable type.
  void global(const clang::VarDecl &variable, clang::SourceLocation at) {
    const clang::VarDecl *canonical = variable.getCanonicalDecl();
    if (!variable.hasGlobalStorage() ||
        variable.getTLSKind() != clang::VarDecl::TLS_None ||
        isLibrary(variable) || variable.getType()->isDependentType() ||
        globals.contains(canonical))
      return;
    // (`extern char **environ;`, as its manual page says to declare it.)
    if (variable.getDeclContext()->getRedeclContext()->isTranslationUnit() &&
        variable.getDefinition() == nullptr &&
        variable.getIdentifier() != nullptr &&
        core::LibrarySpec::shipped().global(variable.getName()))
      return;
    const clang::QualType type = variable.getType();
    const CxxKinds::Relying noted(kinds, at);
    if (kinds.shareable(type) ||
        (type.isConstQualified() && kinds.frozen(type)))
      return;
    // A `const` global whose value is a constant points only at constants
    // and at other globals: the unit's are checked in turn, and one defined
    // elsewhere is checked here, as if safe code named it.
    if (type.isConstQualified() && variable.hasConstantInitialization() &&
        !kinds.holdsMutable(type)) {
      const auto visit = [&](const clang::Stmt *statement,
                             const auto &self) -> void {
        if (statement == nullptr)
          return;
        if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement))
          if (const auto *other =
                  llvm::dyn_cast<clang::VarDecl>(named->getDecl());
              other != nullptr && other->getDefinition() == nullptr &&
              !hasAnnotate(*other, GuardedAnnotation))
            global(*other, at);
        for (const clang::Stmt *child : statement->children())
          self(child, self);
      };
      visit(variable.getAnyInitializer(), visit);
      return;
    }
    // One whose value is made when the program starts may view literals and
    // other globals, and nothing else.
    if (type.isConstQualified() && kinds.frozenViews(type) &&
        StaticViews(kinds).only(variable.getAnyInitializer()))
      return;
    // A table of callables, each written there.
    if (type.isConstQualified() && kinds.frozenCalls(type) &&
        StaticViews(kinds, /*withCalls=*/true)
            .only(variable.getAnyInitializer()) &&
        StaticViews(kinds).fixedCallables(variable.getAnyInitializer()))
      return;
    globals.insert(canonical);
    if (!type.isConstQualified())
      kinds.want(at, {.kind = Want::Kind::Const,
                      .declaration = &variable,
                      .expression = nullptr,
                      .keeper = nullptr,
                      .subjects = {}});
    report(at, rule::ThreadShare,
           "every thread can reach the global '" + variable.getNameAsString() +
               "', and '" + shownType(type, ast) + "' is not safe to share",
           at,
           type.isConstQualified()
               ? thawed(type)
               : "make it 'thread_local' if each thread should have its own, "
                 "'const' if it never changes, or a class that locks its "
                 "members; 'weavec explain thread-share' shows each");
  }

private:
  llvm::DenseSet<const clang::VarDecl *> globals;

  /// Why a global that is `const` already is not immutable.
  [[nodiscard]] std::string thawed(clang::QualType type) {
    const std::string own =
        "; or make the global 'thread_local', and each thread has its own";
    const clang::FieldDecl *member = kinds.thaws(type);
    const clang::QualType held = member != nullptr ? member->getType() : type;
    const std::string spelled =
        "'" + held.getUnqualifiedType().getAsString(ast.getPrintingPolicy()) +
        "'";
    const std::string what =
        member == nullptr
            ? "a 'const' " + spelled
            : "the member '" + member->getNameAsString() + "' of '" +
                  member->getParent()->getNameAsString() + "'";
    if (member != nullptr && member->isMutable())
      return what +
             " is 'mutable', so 'const' does not keep it from changing; "
             "make it a 'std::atomic', or lock it with a 'std::mutex' "
             "member" +
             own;
    if (kinds.frozenCalls(held) && !kinds.frozenViews(held))
      return what + (member != nullptr ? ", a " + spelled + "," : "") +
             " holds callables, and a call of one may change what it "
             "captured; write each in the initializer as a lambda that "
             "captures nothing" +
             own;
    if (kinds.tracked(held) && kinds.frozenViews(held))
      return what + (member != nullptr ? ", a " + spelled + "," : "") +
             " may view what is not 'const' or what dies first; initialize it "
             "only from string literals and other 'const' globals, or keep "
             "what it views ('std::string')" +
             own;
    return what + (member != nullptr ? ", a " + spelled + "," : "") +
           " leads to what can change through a 'const' object; keep the "
           "value itself, a 'std::shared_ptr<const T>', or a class that locks "
           "its members" +
           own;
  }

  /// RFC 0053, amendment 112: who gives a function a `Base &` goes by what a
  /// `Base` owns, and may borrow from the rest of the object it is a part of.
  void checkDowncast(const clang::CastExpr &cast) {
    const auto pointee = [](clang::QualType type) {
      return type->isPointerType() ? type->getPointeeType()
                                   : type.getNonReferenceType();
    };
    const clang::CXXRecordDecl *base =
        pointee(cast.getSubExpr()->getType())->getAsCXXRecordDecl();
    const clang::CXXRecordDecl *derived =
        pointee(cast.getType())->getAsCXXRecordDecl();
    if (base == nullptr || derived == nullptr || !base->hasDefinition() ||
        !derived->hasDefinition() ||
        kinds.tellsDerived(*base->getDefinition(), *derived->getDefinition()))
      return;
    const std::string name = base->getNameAsString();
    const std::string to = derived->getNameAsString();
    castError(cast.getExprLoc(),
              "a '" + name + "' is converted to a '" + to +
                  "', which owns more, and nothing tells a caller that a '" +
                  name + "' may be one",
              "take a '" + to + "'; or keep what differs in a member of '" +
                  name + "' (a 'std::variant'); or give '" + name +
                  "' a virtual destructor, 'virtual ~" + name +
                  "() = default;': callers then expect any class derived from "
                  "it, and borrow less");
  }

  void castError(clang::SourceLocation at, const std::string &message,
                 const std::string &fix) {
    error(at, rule::PointerCast, message, fix);
  }

  bool notModeled(clang::SourceLocation at, const std::string &what,
                  const std::string &fix) {
    error(at, rule::NotModeled, what + " is not followed by the rules", fix);
    return true;
  }

  /// A library smart pointer: an owner the table says `reset` resets
  /// (`std::unique_ptr`), or a shared one (`std::shared_ptr`).
  [[nodiscard]] static bool smartPointer(const clang::CXXRecordDecl &record) {
    return isLibrary(record) &&
           (CxxKinds::shared(&record) ||
            (record.hasAttr<clang::OwnerAttr>() &&
             core::LibrarySpec::shipped().classMember(
                 CxxKinds::qualifiedName(record), "resets", "reset")));
  }

  /// RFC 0047 §4: a block `new` makes that a smart pointer takes in the
  /// same expression (`std::unique_ptr<T>(new T(...))`, `p.reset(new T)`):
  /// no path leaves it without an owner.
  [[nodiscard]] bool ownedAtOnce(const clang::Expr &expression) const {
    // (`std::shared_ptr` has its `reset` from a base in some libraries.)
    const auto smart = [](const clang::FunctionDecl &taker,
                          const clang::CXXRecordDecl *of) {
      return of != nullptr && smartPointer(*of) && taker.getNumParams() >= 1 &&
             taker.getParamDecl(0)->getType()->isPointerType();
    };
    // The smart pointer deletes as it was declared: `new T[n]` only into
    // `T[]`, `new T` only into `T`, and a derived object only through a base
    // whose destructor is virtual.
    const auto *made = llvm::dyn_cast<clang::CXXNewExpr>(&expression);
    const auto matches = [&](const clang::FunctionDecl &taker,
                             const clang::CXXRecordDecl *of) {
      const auto *specialization =
          llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(of);
      if (made == nullptr || specialization == nullptr ||
          specialization->getTemplateArgs().size() == 0 ||
          specialization->getTemplateArgs()[0].getKind() !=
              clang::TemplateArgument::Type)
        return false;
      const clang::QualType element =
          specialization->getTemplateArgs()[0].getAsType();
      if (element->isArrayType() != made->isArray())
        return false;
      const clang::QualType pointee =
          taker.getParamDecl(0)->getType()->getPointeeType();
      if (clang::ASTContext::hasSameUnqualifiedType(pointee,
                                                    made->getAllocatedType()))
        return true;
      const clang::CXXRecordDecl *base = pointee->getAsCXXRecordDecl();
      const clang::CXXDestructorDecl *destructor =
          base == nullptr || !base->hasDefinition()
              ? nullptr
              : base->getDefinition()->getDestructor();
      return !made->isArray() && destructor != nullptr &&
             destructor->isVirtual();
    };
    const clang::Expr *current = &expression;
    for (unsigned depth = 0; depth < 6; ++depth) {
      const auto parents = ast.getParents(*current);
      if (parents.empty())
        return false;
      const auto *construct = parents[0].get<clang::CXXConstructExpr>();
      // Amendment 24: `std::locale(base, new Facet)`, unless the locale would
      // hide what the facet borrows.
      if (construct != nullptr && made != nullptr && !made->isArray() &&
          isStandard(*construct->getConstructor()) &&
          core::LibrarySpec::shipped().functionIs(
              CxxKinds::qualifiedName(*construct->getConstructor()), "adopts"))
        return !kinds.view(made->getAllocatedType()) &&
               !kinds.holdsErased(made->getAllocatedType()) &&
               !kinds.borrowing(made->getAllocatedType()->getAsCXXRecordDecl());
      if (construct != nullptr)
        return construct->getNumArgs() >= 1 &&
               construct->getArg(0) == current &&
               smart(*construct->getConstructor(),
                     construct->getConstructor()->getParent()) &&
               matches(*construct->getConstructor(),
                       construct->getConstructor()->getParent());
      if (const auto *call = parents[0].get<clang::CXXMemberCallExpr>()) {
        if (call->getMethodDecl() == nullptr)
          return false;
        clang::QualType object =
            call->getImplicitObjectArgument()->IgnoreParenImpCasts()->getType();
        if (object->isPointerType())
          object = object->getPointeeType();
        const clang::CXXRecordDecl *of = object->getAsCXXRecordDecl();
        return call->getMethodDecl()->getName() == "reset" &&
               call->getNumArgs() >= 1 && call->getArg(0) == current &&
               smart(*call->getMethodDecl(), of) &&
               matches(*call->getMethodDecl(), of);
      }
      const auto *next = parents[0].get<clang::Expr>();
      if (next == nullptr ||
          !llvm::isa<clang::ImplicitCastExpr, clang::ParenExpr>(next))
        return false;
      current = next;
    }
    return false;
  }

  /// RFC 0047 §3: a pointer to an object viewed as its bytes: `const char`,
  /// `const unsigned char` or `const std::byte`, and the same without
  /// `const` for a trivially copyable object that holds no pointer.
  [[nodiscard]] bool byteView(clang::QualType from, clang::QualType to,
                              bool glvalue) const {
    if (!glvalue) {
      if (!from->isPointerType() || !to->isPointerType())
        return false;
      from = from->getPointeeType();
      to = to->getPointeeType();
    } else if (to->isReferenceType()) {
      to = to.getNonReferenceType();
    }
    const clang::QualType canonical = to.getCanonicalType();
    if (!(canonical->isCharType() || canonical->isStdByteType()) ||
        from->isVoidType() || from->isFunctionType() ||
        from->isIncompleteType() ||
        (from.isConstQualified() && !to.isConstQualified()))
      return false;
    // RFC 0051 §4.2: a byte written into a `bool` forges a value it may
    // not hold.
    return to.isConstQualified() || (from.isTriviallyCopyableType(ast) &&
                                     !holdsPointer(from) && !holdsBool(from));
  }

  /// RFC 0047 §3: a pointer to a plain struct converted to a pointer to
  /// another where it is passed to a C library function that is told how many
  /// bytes are there (the table's `bytes`, or a wrapper that reads the
  /// length): the function takes the object as that many bytes, whatever its
  /// parameter's type says, and the call checks that the object has them
  /// (`bind(fd, reinterpret_cast<const sockaddr *>(&address), size)`).
  [[nodiscard]] bool countedArgument(const clang::CastExpr &cast,
                                     clang::QualType from,
                                     clang::QualType to) const {
    if (!from->isPointerType() || !to->isPointerType() ||
        dropsConst(from, to, /*glvalue=*/false))
      return false;
    from = from->getPointeeType();
    to = to->getPointeeType();
    const auto plain = [&](clang::QualType type) {
      return type->isRecordType() && !type->isIncompleteType() &&
             type.isTriviallyCopyableType(ast) && !holdsPointer(type) &&
             !holdsBool(type);
    };
    if (!plain(from) || !plain(to))
      return false;
    const clang::Expr *argument = &cast;
    const clang::CallExpr *call = nullptr;
    while (call == nullptr) {
      const auto parents = ast.getParents(*argument);
      const auto *up =
          parents.empty() ? nullptr : parents[0].get<clang::Expr>();
      if (up == nullptr)
        return false;
      call = llvm::dyn_cast<clang::CallExpr>(up);
      if (call == nullptr &&
          !llvm::isa<clang::ImplicitCastExpr, clang::ParenExpr>(up))
        return false;
      if (call == nullptr)
        argument = up;
    }
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr || callee->getIdentifier() == nullptr ||
        !callee->isExternC() || !isLibrary(*callee))
      return false;
    const auto at = llvm::find(call->arguments(), argument);
    if (at == call->arg_end())
      return false;
    const auto match = core::LibrarySpec::shipped().lookup(
        callee->getName().str(), call->getNumArgs());
    const int row =
        match
            ? match->rowArgument(static_cast<unsigned>(at - call->arg_begin()))
            : -1;
    if (row < 0 || static_cast<std::size_t>(row) >= match->entry->params.size())
      return false;
    const core::LibraryParam &parameter =
        match->entry->params[static_cast<std::size_t>(row)];
    return parameter.effect == core::LibraryParam::Effect::Borrow &&
           parameter.access != core::LibraryParam::Access::None &&
           (parameter.bytes.has_value() || match->entry->wrapper.has_value());
  }

  [[nodiscard]] static bool dropsConst(clang::QualType from, clang::QualType to,
                                       bool glvalue) {
    if (glvalue)
      return from.isConstQualified() && !to.isConstQualified();
    if (!from->isPointerType() || !to->isPointerType())
      return false;
    return from->getPointeeType().isConstQualified() &&
           !to->getPointeeType().isConstQualified();
  }

  [[nodiscard]] bool holdsPointer(clang::QualType type) const {
    type = type.getCanonicalType();
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    if (type->isAnyPointerType() || type->isMemberPointerType() ||
        type->isReferenceType())
      return true;
    const clang::RecordDecl *record = type->getAsRecordDecl();
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr)
      return false;
    return llvm::any_of(record->fields(),
                        [this](const clang::FieldDecl *field) {
                          return holdsPointer(field->getType());
                        });
  }

  /// The functions with no body here whose annotations were checked.
  llvm::SmallPtrSet<const clang::FunctionDecl *, 8> declared;

  void checkAnnotations(clang::QualType type, clang::SourceLocation at) {
    // RFC 0046 §8: WEAVEC_SENDS is for a callable whose type hides what it
    // captured.
    if (hasAnnotation(annotationsOf(type, ast), SendsAnnotation) &&
        !kinds.erased(type) && !kinds.hides(type)) {
      error(at, rule::BadAnnotation,
            "WEAVEC_SENDS is on a parameter whose type is not a callable "
            "that hides what it captured",
            "put it on a 'std::function' or another erased callable; a "
            "template's callable needs none");
      return;
    }
    // RFC 0053, amendment 108: a view that is only lent. Amendment 116: or an
    // object of an aliased class.
    if (hasAnnotation(annotationsOf(type, ast), BorrowedAnnotation) &&
        !(CxxKinds::pointerLike(type) &&
          CxxKinds::aliased(type->getPointeeType()->getAsCXXRecordDecl())) &&
        (type->isPointerType() ||
         !(type->isReferenceType() || kinds.pureView(type) ||
           kinds.holdsCoroutine(type)) ||
         CxxKinds::anyCallable(type.getNonReferenceType()) ||
         kinds.erased(type.getNonReferenceType()))) {
      error(
          at, rule::BadAnnotation,
          "WEAVEC_BORROWED is on a parameter that is neither a view passed by "
          "value nor a reference",
          "it says that nothing of a view ('std::string_view', 'std::span'), "
          "or of what a reference names, outlives the call, in the result or "
          "elsewhere; a pointer or a callable with no annotation is lent for "
          "the call already");
      return;
    }
    if (!CxxKinds::pointerLike(type))
      return;
    // RFC 0047 §4 (D3): ownership is C's; a bound is both languages'.
    for (const TypeAnnotation &annotation : annotationsOf(type, ast))
      if (annotation.name == OwnedAnnotation ||
          annotation.name == DropsAnnotation ||
          annotation.name == PreservesAnnotation ||
          annotation.name == KeptByAnnotation ||
          annotation.name == LockedAnnotation ||
          annotation.name == UnsharedAnnotation) {
        error(at, rule::BadAnnotation,
              // (`weavec.kept_by` is WEAVEC_KEPT_BY.)
              "WEAVEC_" + annotation.name.rsplit('.').second.upper() +
                  " is Safe C's, and a safe C++ function does not use it",
              annotation.name == PreservesAnnotation
                  ? "a function that releases nothing of what it is given "
                    "takes a reference to 'const'; one that adds to an arena "
                    "gives out indexes, or pointers that its class keeps"
                  : "an owner is a 'std::unique_ptr' or a container; a "
                    "destructor releases what a class owns");
        return;
      }
  }
};

/// RFC 0045 §5: the standard library's functions a safe function calls
/// whose preconditions the library's hardening checks: a function of
/// namespace `std` with a name the standard does not reserve, of a class
/// that is no view, none of whose parameters is a pointer, a view or a
/// callable; and the destruction, the copy and the move of what the
/// function holds. RFC 0050 §2.1, §2.2: a view whose element access the
/// library checks (the table's `checked` classes) is as an owner: its
/// members are trusted, and so is a function that takes one. Nothing is
/// trusted in a unit whose library does not check (§2.5).
class TrustedCalls final : public CodeVisitor<TrustedCalls> {
public:
  TrustedCalls(clang::ASTContext &ast, CxxKinds &kinds, SafeUnit &unit,
               clang::ASTNameGenerator &names)
      : ast(ast), kinds(kinds), unit(unit), names(names) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitCallExpr(clang::CallExpr *call) {
    if (const clang::FunctionDecl *callee = call->getDirectCallee())
      consider(*callee);
    return true;
  }
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *construct) {
    if (const clang::CXXConstructorDecl *constructor =
            construct->getConstructor()) {
      consider(*constructor);
      madeView(*constructor);
    }
    destroyed(construct->getType());
    return true;
  }
  bool VisitVarDecl(clang::VarDecl *variable) {
    destroyed(variable->getType());
    return true;
  }
  bool VisitCXXBindTemporaryExpr(clang::CXXBindTemporaryExpr *temporary) {
    if (const clang::CXXDestructorDecl *destructor =
            temporary->getTemporary()->getDestructor())
      consider(*destructor);
    return true;
  }
  bool VisitCXXForRangeStmt(clang::CXXForRangeStmt *loop) {
    rangeFor(*loop);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  /// What an implicit member of a safe class does to a member or base of
  /// type `type`.
  void members(clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition())
      return;
    record = record->getDefinition();
    for (const clang::CXXConstructorDecl *constructor : record->ctors())
      if (constructor->isCopyOrMoveConstructor() ||
          constructor->isDefaultConstructor())
        consider(*constructor);
    for (const clang::CXXMethodDecl *method : record->methods())
      if (method->isCopyAssignmentOperator() ||
          method->isMoveAssignmentOperator())
        consider(*method);
    destroyed(type);
  }

  /// The calls of safe `function` (a lambda's loops are the function's).
  void walk(clang::FunctionDecl &function) {
    within = &function;
    TraverseDecl(&function);
  }

  /// RFC 0050 §2.3: a checked view made by a constructor that is not
  /// trusted (from a pointer or an iterator, and a count or an end): where
  /// the view keeps its pointer and count, so that the view is guarded once
  /// where it is made.
  void madeView(const clang::CXXConstructorDecl &constructor) {
    const clang::CXXRecordDecl *record = constructor.getParent();
    if (!unit.hardened || !checkedView(record) || constructor.isDeleted() ||
        constructor.isDependentContext() || textOf(constructor).has_value() ||
        llvm::none_of(constructor.parameters(),
                      [this](const clang::ParmVarDecl *parameter) {
                        return forbiddenParameter(parameter->getType());
                      }))
      return;
    llvm::StringSet<> symbols;
    symbolsOf(constructor, names, symbols);
    for (const auto &symbol : symbols)
      unit.viewMakers[symbol.getKey()] = *viewLayout(record);
  }

private:
  clang::ASTContext &ast;
  CxxKinds &kinds;
  SafeUnit &unit;
  clang::ASTNameGenerator &names;
  const clang::FunctionDecl *within = nullptr; ///< The function walked.
  /// The classes of which it is known whether the library reads nothing
  /// through their objects (`onlyHolds`).
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> holders;

  /// Where a view of `record` keeps its pointer and its count, in it or in
  /// a member of it (libstdc++ keeps a `std::span`'s count in an extent's
  /// storage); none when either is not found, and then the view is not
  /// trusted.
  static std::optional<SafeUnit::ViewLayout>
  viewLayout(const clang::CXXRecordDecl *record) {
    record = record != nullptr ? record->getDefinition() : nullptr;
    if (record == nullptr || record->isDependentType() ||
        record->isInvalidDecl())
      return std::nullopt;
    const clang::ASTContext &ast = record->getASTContext();
    SafeUnit::ViewLayout layout;
    bool pointer = false;
    const std::function<void(const clang::RecordDecl &, std::uint64_t)> walk =
        [&](const clang::RecordDecl &in, std::uint64_t base) {
          const clang::ASTRecordLayout &laid = ast.getASTRecordLayout(&in);
          for (const clang::FieldDecl *field : in.fields()) {
            const clang::QualType type = field->getType();
            const std::uint64_t offset =
                base + (laid.getFieldOffset(field->getFieldIndex()) /
                        ast.getCharWidth());
            if (type->isPointerType() && !pointer) {
              pointer = true;
              layout.pointerOffset = offset;
              const clang::QualType element = type->getPointeeType();
              if (!element->isIncompleteType() && !element->isVoidType())
                layout.elementSize = static_cast<std::uint64_t>(
                    ast.getTypeSizeInChars(element).getQuantity());
            } else if (type->isIntegerType() && layout.countOffset < 0) {
              layout.countOffset = static_cast<std::int64_t>(offset);
              layout.countWidth = ast.getTypeSize(type) / ast.getCharWidth();
            } else if (const clang::RecordDecl *member =
                           type->getAsRecordDecl();
                       member != nullptr &&
                       member->getDefinition() != nullptr &&
                       !member->isDependentType()) {
              walk(*member->getDefinition(), offset);
            }
          }
        };
    walk(*record, 0);
    // A view whose count is its type's (a `std::span` of a static extent);
    // a dynamic extent (all ones) is no count.
    if (layout.countOffset < 0)
      if (const auto *specialization =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record))
        for (const clang::TemplateArgument &argument :
             specialization->getTemplateArgs().asArray())
          if (argument.getKind() == clang::TemplateArgument::Integral &&
              !argument.getAsIntegral().isAllOnes())
            layout.constant = argument.getAsIntegral().getZExtValue();
    if (!pointer || (layout.countOffset < 0 && layout.constant == 0))
      return std::nullopt;
    return layout;
  }

  /// RFC 0050 §2.4: a range-based `for` over an array, a library container
  /// or a checked view reads an element only after comparing its iterator
  /// with the end, and `stale-borrow` keeps the range from changing in the
  /// loop: the iterator's calls the loop makes (at its colon, where Clang
  /// puts them) are trusted call sites.
  void rangeFor(const clang::CXXForRangeStmt &loop) {
    const clang::SourceLocation colon = loop.getColonLoc();
    const clang::Expr *range = loop.getRangeInit();
    if (!unit.hardened || colon.isInvalid() || colon.isMacroID() ||
        range == nullptr || loop.getBeginStmt() == nullptr)
      return;
    const clang::QualType type = range->getType().getNonReferenceType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (!type->isArrayType() &&
        (record == nullptr || !isLibrary(*record) || reserved(*record) ||
         (!checkedView(record) && kinds.viewClass(record))))
      return;
    const clang::PresumedLoc at = ast.getSourceManager().getPresumedLoc(colon);
    if (at.isInvalid())
      return;
    const std::string place =
        (llvm::sys::path::filename(at.getFilename()) + ":" +
         llvm::Twine(at.getLine()) + ":" + llvm::Twine(at.getColumn()))
            .str();
    const auto *begin = llvm::dyn_cast_or_null<clang::VarDecl>(
        loop.getBeginStmt()->getSingleDecl());
    if (begin != nullptr && begin->getType()->isPointerType() &&
        within != nullptr && !within->isDependentContext())
      symbolsOf(*within, names, unit.rangeLoops, "", ":" + place);
    // The begin, the end, the comparison and the step: their calls; the
    // element: the dereference alone, not what the loop's variable makes of
    // it.
    for (const clang::Stmt *part :
         {static_cast<const clang::Stmt *>(loop.getBeginStmt()),
          static_cast<const clang::Stmt *>(loop.getEndStmt()),
          static_cast<const clang::Stmt *>(loop.getCond()),
          static_cast<const clang::Stmt *>(loop.getInc())})
      rangeCalls(part, colon, place, /*element=*/false);
    if (const clang::VarDecl *variable = loop.getLoopVariable();
        variable != nullptr && variable->getInit() != nullptr)
      rangeCalls(variable->getInit(), colon, place, /*element=*/true);
  }
  void rangeCalls(const clang::Stmt *statement, clang::SourceLocation colon,
                  const std::string &place, bool element) {
    if (statement == nullptr)
      return;
    const auto *call = llvm::dyn_cast<clang::CallExpr>(statement);
    const auto *star = llvm::dyn_cast<clang::CXXOperatorCallExpr>(statement);
    if (call != nullptr && call->getExprLoc() == colon &&
        (!element ||
         (star != nullptr && star->getOperator() == clang::OO_Star)))
      if (const clang::FunctionDecl *callee = call->getDirectCallee();
          callee != nullptr && isLibrary(*callee))
        symbolsOf(*callee, names, unit.rangeLoops, place + ":");
    for (const clang::Stmt *child : statement->children())
      rangeCalls(child, colon, place, element);
  }

  void destroyed(clang::QualType type) {
    type = type.getNonReferenceType();
    while (const clang::ArrayType *array = type->getAsArrayTypeUnsafe())
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr && record->hasDefinition())
      if (const clang::CXXDestructorDecl *destructor =
              record->getDefinition()->getDestructor())
        consider(*destructor);
  }

  [[nodiscard]] static bool reserved(const clang::NamedDecl &declaration) {
    const clang::IdentifierInfo *identifier = declaration.getIdentifier();
    if (identifier == nullptr)
      return false;
    const llvm::StringRef name = identifier->getName();
    return name.starts_with("__") ||
           (name.size() > 1 && name[0] == '_' && llvm::isUpper(name[1]));
  }

  /// RFC 0050 §2: a library view the table says the library checks, whose
  /// pointer and count the compiler can find (§2.3).
  [[nodiscard]] static bool checkedView(const clang::CXXRecordDecl *record) {
    return trustViews && record != nullptr && isLibrary(*record) &&
           core::LibrarySpec::shipped().classIs(
               CxxKinds::qualifiedName(*record), "checked") &&
           viewLayout(record).has_value();
  }

  /// RFC 0050, amendment 15: a format string whose arguments the compiler
  /// compared with it.
  [[nodiscard]] static bool isFormat(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr && isLibrary(*record) &&
           core::LibrarySpec::shipped().classIs(
               CxxKinds::qualifiedName(*record), "formats");
  }

  /// RFC 0045, amendment 30: whether `function` uses what it is given with no
  /// check in any library: the number of a bucket, or which elements of a
  /// `std::valarray` it is about.
  [[nodiscard]] static bool unchecked(const clang::FunctionDecl &function) {
    const core::LibrarySpec &table = core::LibrarySpec::shipped();
    const auto unhardened = [&](clang::QualType type) {
      const clang::CXXRecordDecl *record =
          type.getNonReferenceType()->getAsCXXRecordDecl();
      return record != nullptr && isLibrary(*record) &&
             table.classIs(CxxKinds::qualifiedName(*record), "unhardened");
    };
    if (unhardened(function.getReturnType()) ||
        llvm::any_of(function.parameters(),
                     [&](const clang::ParmVarDecl *parameter) {
                       return unhardened(parameter->getType());
                     }))
      return true;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    if (method == nullptr)
      return false;
    const std::string name = CxxKinds::qualifiedName(*method->getParent());
    return table.classIs(name, "unhardened") ||
           (method->getNumParams() != 0 &&
            (method->getDeclName().isIdentifier() ||
             method->getOverloadedOperator() == clang::OO_Subscript) &&
            table.classMember(name, "unchecked", method->getNameAsString()));
  }

  /// The library may read through what an argument of `type` is or holds, with
  /// nothing that checks it.
  // NOLINTNEXTLINE(misc-no-recursion)
  [[nodiscard]] bool forbiddenParameter(clang::QualType type) {
    const clang::QualType object = type.getNonReferenceType();
    if (object->isPointerType() || object->isFunctionType() ||
        object->isMemberPointerType())
      return true;
    const clang::CXXRecordDecl *record = object->getAsCXXRecordDecl();
    if (checkedView(record) || isFormat(type))
      return false;
    if (record == nullptr)
      return false;
    if (record->isLambda() || kinds.erased(object) ||
        CxxKinds::pointerClass(object))
      return true;
    if (isLibrary(*record) && !holdsValues(record))
      return kinds.viewClass(record) && !holdsNothing(object);
    const auto found = holders.find(record->getCanonicalDecl());
    if (found != holders.end())
      return !found->second;
    // (A class that contains itself, by a pointer's or a vector's type.)
    holders[record->getCanonicalDecl()] = true;
    const bool holds = onlyHolds(*record);
    holders[record->getCanonicalDecl()] = holds;
    return !holds;
  }

  /// RFC 0045, amendment 32: a class of the library whose objects hold what
  /// they were given (a container, a smart pointer, a pair), and not where
  /// something is.
  [[nodiscard]] static bool holdsValues(const clang::CXXRecordDecl *record) {
    return record != nullptr && isLibrary(*record) &&
           !record->hasAttr<clang::PointerAttr>() &&
           core::LibrarySpec::shipped().classIs(
               CxxKinds::qualifiedName(*record), "values");
  }

  /// Amendment 32: the library reads nothing through what an object of `record`
  /// has in it: a class of the library that holds values, each of which it may
  /// be given, or a class of the program that the library can only copy, since
  /// it is no iterator, no range and no callable, and is converted to no
  /// pointer.
  // NOLINTNEXTLINE(misc-no-recursion)
  [[nodiscard]] bool onlyHolds(const clang::CXXRecordDecl &record) {
    if (isLibrary(record)) {
      const auto *made =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
      return made == nullptr ||
             llvm::none_of(CxxKinds::typeArguments(*made),
                           // NOLINTNEXTLINE(misc-no-recursion)
                           [this](clang::QualType argument) {
                             return forbiddenParameter(argument);
                           });
    }
    const clang::CXXRecordDecl *defined = record.getDefinition();
    if (defined == nullptr || CxxKinds::coroutineClass(defined))
      return false;
    // NOLINTNEXTLINE(misc-no-recursion)
    const auto leads = [this](const clang::Decl *declaration) {
      if (const auto *made =
              llvm::dyn_cast<clang::FunctionTemplateDecl>(declaration))
        declaration = made->getTemplatedDecl();
      const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(declaration);
      if (method == nullptr)
        return false;
      if (const auto *to = llvm::dyn_cast<clang::CXXConversionDecl>(method))
        return to->getConversionType()->isDependentType() ||
               forbiddenParameter(to->getConversionType());
      switch (method->getOverloadedOperator()) {
      case clang::OO_Star:
        return method->getNumParams() == 0;
      case clang::OO_Arrow:
      case clang::OO_Call:
        return true;
      default:
        return method->getIdentifier() != nullptr &&
               (method->getName() == "begin" || method->getName() == "data");
      }
    };
    return llvm::none_of(defined->decls(), leads) &&
           llvm::none_of(defined->bases(),
                         // NOLINTNEXTLINE(misc-no-recursion)
                         [this](const clang::CXXBaseSpecifier &base) {
                           return forbiddenParameter(base.getType());
                         });
  }

  /// The type of an object that is `type` or a reference to one.
  [[nodiscard]] static clang::QualType plain(clang::QualType type) {
    return type.getNonReferenceType().getCanonicalType().getUnqualifiedType();
  }

  /// The types that `type`, a class template's, was made of, without the
  /// library's own that hold nothing (an allocator, `std::less`).
  [[nodiscard]] static llvm::SmallVector<clang::QualType, 4>
  heldBy(clang::QualType type) {
    const auto *made =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type.getNonReferenceType()->getAsCXXRecordDecl());
    if (made == nullptr || !isLibrary(*made))
      return {};
    llvm::SmallVector<clang::QualType, 4> held = CxxKinds::typeArguments(*made);
    llvm::erase_if(held, holdsNothing);
    return held;
  }

  /// A class of the library whose objects have no bytes of their own (an
  /// allocator, `std::less`).
  [[nodiscard]] static bool holdsNothing(clang::QualType type) {
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record != nullptr && isLibrary(*record) && record->hasDefinition() &&
           record->isEmpty();
  }

  /// The class that `function` is a member of, or `std::make_pair` and its like
  /// make an object of (null for any other).
  [[nodiscard]] clang::QualType madeOrOwn(const clang::FunctionDecl &function) {
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function))
      return ast.getCanonicalTagType(method->getParent());
    return core::LibrarySpec::shipped().functionIs(
               CxxKinds::qualifiedName(function), "makes")
               ? function.getReturnType()
               : clang::QualType();
  }

  /// Amendment 32: `function` is a member of a class that holds values, or
  /// makes an object of one, and its `parameter` is one of them
  /// (`v.push_back(p)`, `std::make_pair(k, p)`), two in a pair (`m.insert`) or
  /// a list of them in braces, or is of that class itself: it is stored or
  /// compared, and not followed. (What a template is given may be made into a
  /// value of another type, as a string is from a pointer.)
  [[nodiscard]] bool takesElement(const clang::FunctionDecl &function,
                                  const clang::ParmVarDecl &parameter) {
    const clang::QualType type = plain(parameter.getType());
    const clang::QualType of = madeOrOwn(function);
    const core::LibrarySpec &table = core::LibrarySpec::shipped();
    if (of.isNull())
      return takesAlike(function, parameter);
    if (!holdsValues(of->getAsCXXRecordDecl()))
      return false;
    if (plain(of) == type)
      return true;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    const llvm::SmallVector<clang::QualType, 4> held = heldBy(of);
    const auto isHeld = [&](clang::QualType each) {
      return llvm::is_contained(llvm::map_range(held, plain), plain(each));
    };
    if (method == nullptr || method->getPrimaryTemplate() != nullptr) {
      if (held.empty())
        return false;
      // (Each part of a pair from what stands in its place: `m.emplace(k, p)`,
      // `pairs.emplace_back(k, p)`, `m.insert(std::make_pair(k, p))`.)
      const unsigned index = parameter.getFunctionScopeIndex();
      const auto inPlace = [&](llvm::ArrayRef<clang::QualType> parts) {
        const llvm::SmallVector<clang::QualType, 4> given = heldBy(type);
        return (parts.size() == function.getNumParams() &&
                plain(parts[index]) == type) ||
               (holdsValues(type->getAsCXXRecordDecl()) && parts.size() > 1 &&
                llvm::equal(parts, given,
                            [](clang::QualType one, clang::QualType other) {
                              return plain(one) == plain(other);
                            }));
      };
      if (inPlace(held))
        return true;
      if (method == nullptr || llvm::isa<clang::CXXConstructorDecl>(method))
        return false;
      if (holdsValues(held.front()->getAsCXXRecordDecl()) &&
          inPlace(heldBy(held.front())))
        return true;
      return plain(held.front()) == type &&
             method->getIdentifier() != nullptr &&
             table.classMember(CxxKinds::qualifiedName(*method->getParent()),
                               "makes", method->getName());
    }
    if (isHeld(type))
      return true;
    const clang::CXXRecordDecl *parts = type->getAsCXXRecordDecl();
    if (parts == nullptr || !isLibrary(*parts))
      return false;
    const std::string name = CxxKinds::qualifiedName(*parts);
    return (table.classIs(name, "values") ||
            table.classMember(name, "starts", "begin")) &&
           llvm::all_of(heldBy(type), isHeld);
  }

  /// Amendment 32: a function that is no member, and is given references to
  /// values of one class that holds them, or to two things it swaps
  /// (`std::swap(a, b)`, `a == b`, `std::get<0>(pair)`): it makes nothing of
  /// another type of them.
  [[nodiscard]] static bool takesAlike(const clang::FunctionDecl &function,
                                       const clang::ParmVarDecl &parameter) {
    const clang::QualType type = plain(parameter.getType());
    const clang::QualType result = function.getReturnType();
    return (holdsValues(type->getAsCXXRecordDecl()) ||
            core::LibrarySpec::shipped().functionIs(
                CxxKinds::qualifiedName(function), "swaps")) &&
           (function.isOverloadedOperator() || result->isReferenceType() ||
            result->getAsCXXRecordDecl() == nullptr || plain(result) == type) &&
           llvm::all_of(function.parameters(),
                        [&](const clang::ParmVarDecl *each) {
                          return each->getType()->isReferenceType() &&
                                 plain(each->getType()) == type;
                        });
  }

  /// What the library does with a pointer to characters that it is given, or
  /// with an array of them.
  enum class Characters : std::uint8_t { None, Text, Unchecked };

  /// Amendment 33: whether `parameter` of `function`, which refers to an array
  /// of characters (`names.emplace_back(buffer)`) or to a pointer to some, may
  /// be made into a string, which ends at the first zero: then it is a text
  /// that is checked where it is given.
  [[nodiscard]] Characters charactersOf(const clang::FunctionDecl &function,
                                        const clang::ParmVarDecl &parameter) {
    const clang::QualType type = plain(parameter.getType());
    const bool array = type->isArrayType();
    if (!array && !type->isPointerType())
      return Characters::None;
    const clang::QualType element =
        array ? ast.getBaseElementType(type) : type->getPointeeType();
    if (!element->isAnyCharacterType() ||
        (array && !type->getPointeeOrArrayElementType()->isAnyCharacterType()))
      return Characters::None;
    const unsigned index = parameter.getFunctionScopeIndex();
    const clang::QualType of = madeOrOwn(function);
    bool text = false;
    if (!of.isNull()) {
      const llvm::SmallVector<clang::QualType, 4> held = heldBy(of);
      text = function.getNumParams() == 1
                 ? llvm::any_of(held, takesTexts)
                 : index < held.size() && takesTexts(held[index]);
    } else {
      // `name == "x"` of an optional, `std::erase(names, "x")`; nothing of it
      // is made where there is no object (`std::size(buffer)`).
      bool objects = false;
      for (const clang::ParmVarDecl *each : function.parameters())
        if (each->getType().getNonReferenceType()->isRecordType()) {
          objects = true;
          text |= takesTexts(each->getType()) ||
                  llvm::any_of(heldBy(each->getType()), takesTexts);
        }
      if (!objects && array)
        return Characters::None;
    }
    return text && element->isCharType() ? Characters::Text
                                         : Characters::Unchecked;
  }

  /// Where the symbol of `function` has the argument that is its parameter
  /// `index`, a reference: from its end, if only arguments of one register
  /// follow, or from its beginning.
  [[nodiscard]] static std::optional<SafeUnit::TextArgument>
  argumentAt(const clang::FunctionDecl &function, unsigned index) {
    const auto simple = [](const clang::ParmVarDecl *each) {
      return each->getType()->isReferenceType() ||
             each->getType()->isScalarType();
    };
    if (!llvm::all_of(function.parameters().drop_front(index), simple))
      return std::nullopt;
    return SafeUnit::TextArgument{.pointer = function.getNumParams() - index,
                                  .count = std::nullopt,
                                  .fromLast = true};
  }

  /// Whether `type` is a class whose functions take strings, or a reference
  /// to one.
  [[nodiscard]] static bool takesTexts(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr && isLibrary(*record) &&
           core::LibrarySpec::shipped().classIs(
               CxxKinds::qualifiedName(*record), "texts");
  }

  /// Amendment 13: `function` takes one pointer to characters, a string or as
  /// many as an argument says, and nothing else that the library's hardening
  /// leaves unchecked (`text == "x"`, `text.append(p, n)`): which arguments of
  /// its symbol they are.
  [[nodiscard]] std::optional<SafeUnit::TextArgument>
  textOf(const clang::FunctionDecl &function) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    const bool member =
        method != nullptr && method->isImplicitObjectMemberFunction();
    if (!(method != nullptr
              ? takesTexts(ast.getCanonicalTagType(method->getParent()))
              : llvm::any_of(function.parameters(),
                             [](const clang::ParmVarDecl *parameter) {
                               return takesTexts(parameter->getType());
                             })))
      return std::nullopt;
    // (An object that is returned in memory: its address comes first. A small
    // one that is copied as bytes is returned in registers.)
    const clang::QualType result = function.getReturnType();
    const clang::CXXRecordDecl *returned = result->getAsCXXRecordDecl();
    const bool inMemory =
        returned != nullptr && !returned->isTriviallyCopyable();
    if (returned != nullptr && !inMemory &&
        ast.getTypeSizeInChars(result).getQuantity() > 16)
      return std::nullopt;
    unsigned at = (member ? 1U : 0U) + (inMemory ? 1U : 0U);
    std::optional<SafeUnit::TextArgument> text;
    bool simple = true; // Each argument before is one of the symbol's.
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const clang::QualType type = parameter->getType();
      if (type->isPointerType() && type->getPointeeType().isConstQualified() &&
          type->getPointeeType()->isCharType()) {
        if (text.has_value() || !simple)
          return std::nullopt;
        text.emplace().pointer = at;
      } else if (forbiddenParameter(type)) {
        return std::nullopt;
      } else if (text.has_value() && type->isIntegerType() &&
                 !parameter->hasDefaultArg()) {
        if (!simple)
          return std::nullopt;
        text->count = at;
      }
      simple &= type->isReferenceType() || type->isScalarType();
      ++at;
    }
    return text;
  }

  /// Amendment 15: `function` takes a format, and after it references to what
  /// it formats (`std::format("{} {}", name, "x")`): those that are strings.
  /// None if it takes something else that nothing checks.
  [[nodiscard]] std::optional<std::vector<SafeUnit::TextArgument>>
  formattedTexts(const clang::FunctionDecl &function) {
    std::vector<SafeUnit::TextArgument> texts;
    bool after = false;
    for (unsigned at = 0; at < function.getNumParams(); ++at) {
      const clang::QualType type = function.getParamDecl(at)->getType();
      if (!after) {
        after = isFormat(type);
        if (!after && forbiddenParameter(type))
          return std::nullopt;
        continue;
      }
      if (!type->isReferenceType())
        return std::nullopt;
      const clang::QualType object = type.getNonReferenceType();
      const bool pointer = object->isPointerType();
      if (pointer && object->getPointeeType()->isVoidType())
        continue; // (Its address is written.)
      if (!pointer && !object->isArrayType()) {
        if (forbiddenParameter(type))
          return std::nullopt;
        continue;
      }
      if (!(pointer
                ? object->getPointeeType()
                : clang::QualType(object->getPointeeOrArrayElementType(), 0))
               ->isCharType())
        return std::nullopt;
      texts.push_back({.pointer = function.getNumParams() - at,
                       .count = std::nullopt,
                       .fromLast = true,
                       .indirect = pointer});
    }
    return texts;
  }

  /// Whether nothing that `function` is given is followed by the library but
  /// `texts`, which are checked where they are given (amendment 33).
  [[nodiscard]] bool givenTexts(const clang::FunctionDecl &function,
                                std::vector<SafeUnit::TextArgument> &texts) {
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      if (takesElement(function, *parameter))
        continue;
      const clang::QualType type = parameter->getType();
      const Characters characters = type->isReferenceType()
                                        ? charactersOf(function, *parameter)
                                        : Characters::None;
      if (characters == Characters::Text) {
        std::optional<SafeUnit::TextArgument> text =
            argumentAt(function, parameter->getFunctionScopeIndex());
        if (!text.has_value())
          return false;
        text->indirect = plain(type)->isPointerType();
        texts.push_back(*text);
      } else if (characters == Characters::Unchecked ||
                 forbiddenParameter(type)) {
        return false;
      }
    }
    return true;
  }

  void consider(const clang::FunctionDecl &function) {
    if (!unit.hardened || !isLibrary(function) || function.isDeleted() ||
        function.isDependentContext() || reserved(function) ||
        unchecked(function))
      return;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    const clang::DeclContext *space =
        function.getDeclContext()->getEnclosingNamespaceContext();
    if (space == nullptr || !space->isStdNamespace())
      return;
    if (method != nullptr) {
      const clang::CXXRecordDecl *record = method->getParent();
      if (reserved(*record) || record->isLambda() ||
          (!checkedView(record) && !holdsValues(record) &&
           (kinds.viewClass(record) || record->hasAttr<clang::PointerAttr>())))
        return;
      // A nested class of another (an iterator of a container) only if its
      // enclosing classes are not reserved either.
      for (const clang::DeclContext *outer = record->getParent();
           outer != nullptr && !outer->isNamespace();
           outer = outer->getParent())
        if (const auto *enclosing = llvm::dyn_cast<clang::CXXRecordDecl>(outer);
            enclosing != nullptr && reserved(*enclosing))
          return;
    }
    std::vector<SafeUnit::TextArgument> texts;
    if (llvm::any_of(function.parameters(),
                     [](const clang::ParmVarDecl *parameter) {
                       return isFormat(parameter->getType());
                     })) {
      std::optional<std::vector<SafeUnit::TextArgument>> formatted =
          formattedTexts(function);
      if (!formatted.has_value())
        return;
      texts = std::move(*formatted);
    } else if (!givenTexts(function, texts)) {
      texts.clear();
      const std::optional<SafeUnit::TextArgument> text = textOf(function);
      if (!text.has_value())
        return;
      texts.push_back(*text);
    }
    if (!texts.empty()) {
      llvm::StringSet<> symbols;
      symbolsOf(function, names, symbols);
      for (const auto &symbol : symbols)
        unit.texts[symbol.getKey()] = texts;
    }
    symbolsOf(function, names, unit.cxxTrusted);
    if (method != nullptr && givesObject(*method))
      symbolsOf(function, names, unit.cxxObjects);
    if (method != nullptr && method->getIdentifier() != nullptr &&
        core::LibrarySpec::shipped().classMember(
            CxxKinds::qualifiedName(*method->getParent()), "strings",
            method->getName()))
      symbolsOf(function, names, unit.givenTexts);
  }

  /// Whether `method` returns a pointer as its class's `operator->` does,
  /// which is null or points to one object. (An owner of an array has none:
  /// what its `get()` returns may be the end of an empty one.)
  [[nodiscard]] static bool givesObject(const clang::CXXMethodDecl &method) {
    const clang::QualType result = method.getReturnType();
    if (!result->isPointerType() || method.getNumParams() != 0)
      return false;
    if (method.getOverloadedOperator() == clang::OO_Arrow)
      return true;
    const auto arrow = [&](const clang::CXXRecordDecl &record) {
      return llvm::any_of(
          record.methods(), [&](const clang::CXXMethodDecl *each) {
            return each->getOverloadedOperator() == clang::OO_Arrow &&
                   each->getReturnType()->isPointerType() &&
                   each->getReturnType().getCanonicalType() ==
                       result.getCanonicalType();
          });
    };
    const clang::CXXRecordDecl *record = method.getParent();
    if (arrow(*record))
      return true;
    // (`std::shared_ptr` takes both from bases of its own.)
    return llvm::any_of(
        record->bases(), [&](const clang::CXXBaseSpecifier &base) {
          const clang::CXXRecordDecl *of = base.getType()->getAsCXXRecordDecl();
          return of != nullptr && of->hasDefinition() && arrow(*of);
        });
  }
};

/// RFC 0053, amendment 249: finds the `thread_local` variables of the program.
class ThreadLocals final : public CodeVisitor<ThreadLocals> {
public:
  ThreadLocals(const clang::ASTContext &ast, CxxKinds &kinds)
      : ast(ast), kinds(kinds) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseDecl(clang::Decl *decl) {
    if (decl != nullptr && !llvm::isa<clang::TranslationUnitDecl>(decl) &&
        ast.getSourceManager().isInSystemHeader(decl->getLocation()))
      return true;
    return RecursiveASTVisitor::TraverseDecl(decl);
  }
  [[nodiscard]] static bool shouldVisitTemplateInstantiations() { return true; }
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (variable->getTLSKind() != clang::VarDecl::TLS_None &&
        !variable->getType()->isDependentType())
      kinds.addThreads(variable->getType());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  const clang::ASTContext &ast;
  CxxKinds &kinds;
};

/// §1: the functions the unit defines in its own files, and the lambdas
/// and instantiations among them.
class CxxUnit final : public CodeVisitor<CxxUnit> {
public:
  CxxUnit(clang::ASTContext &ast, bool unitSafe, SafeUnit &unit,
          const RuleReport &report, const BoundsRules &bounds)
      : ast(ast), unitSafe(unitSafe), unit(unit), report(report),
        bounds(bounds), kinds(ast), rules(ast, kinds, report), names(ast),
        trusted(ast, kinds, unit, names), nodeReads(ast, unit) {
    kinds.threadRules = threadRules;
    kinds.checked = [this](const clang::FunctionDecl &function) {
      return isSafe(function) || (surveying && surveyed(function));
    };
    kinds.fixes = bounds.fixes;
    ThreadLocals(ast, kinds).TraverseDecl(ast.getTranslationUnitDecl());
  }

  /// RFC 0046, amendment 62: the lambdas that a call gives a function whose
  /// threads may change, at the same time, what they read.
  void checkClosures() {
    std::vector<CxxKinds::ClosureNeed> needs = kinds.closureNeeds;
    // (What a function needs of two of its parameters that it passes on, its
    // callers have to give it.)
    for (std::size_t next = 0; next < needs.size(); ++next)
      for (const CxxKinds::ClosurePass &pass : kinds.closurePasses)
        if (pass.use == needs[next].use &&
            llvm::none_of(needs, [&](const CxxKinds::ClosureNeed &each) {
              return each.use == pass.from && each.reads == needs[next].reads;
            }))
          needs.push_back({.use = pass.from,
                           .thread = needs[next].thread,
                           .reads = needs[next].reads});
    for (const CxxKinds::ClosureMeet &meet : kinds.closureMeets) {
      const auto need =
          llvm::find_if(needs, [&](const CxxKinds::ClosureNeed &each) {
            return each.use == meet.use && (!each.reads || meet.changes);
          });
      if (need == needs.end())
        continue;
      const std::string callee = meet.use.callee->getNameAsString();
      const clang::PresumedLoc place =
          ast.getSourceManager().getPresumedLoc(meet.caller->getLocation());
      const ErrorOwner owner{.name = meet.caller->getQualifiedNameAsString(),
                             .file = place.isValid() ? place.getFilename() : "",
                             .line = place.isValid() ? place.getLine() : 0,
                             .function = meet.caller};
      bounds.owner(&owner);
      std::string message = "the lambda ";
      std::string note = "a thread is given one of the two here; ";
      if (meet.both) {
        message += "uses " + meet.name + ", which the other that '" + callee;
        message += "' runs at the same time uses too, and one of them may "
                   "change it";
        note += "let each change what is its own, and join the results after "
                "the call";
      } else {
        message += meet.changes ? "may change " : "reads ";
        message += meet.name + ", which a thread of '" + callee;
        message += need->reads ? "' may be reading at the same time"
                               : "' may be changing at the same time";
        note += meet.changes
                    ? "let the lambda return its result, or change "
                    : "read what the lambda needs before the call of '";
        note += meet.changes ? meet.name + " after the call"
                             : callee + "', and capture that by value";
      }
      report(meet.at, rule::ThreadLent, message, need->thread, note);
      bounds.owner(nullptr);
    }
  }

  /// RFC 0046, amendment 49: the classes with virtual functions whose derived
  /// classes the unit took to be safe to send or share, and those that it
  /// derives and that are not.
  void recordDerived() {
    using Fact = CxxKinds::Fact;
    const auto nameOf = [&](const clang::CXXRecordDecl &record) {
      const clang::QualType type = ast.getCanonicalTagType(&record);
      return type.getAsString(ast.getPrintingPolicy());
    };
    const auto keyOf = [&](const CxxKinds::Leaned &on) {
      return nameOf(*on.record) + "\t" +
             std::to_string(static_cast<unsigned>(on.which));
    };
    for (const CxxKinds::Relied &each : kinds.relied) {
      if (!each.on.record->isExternallyVisible())
        continue;
      const bool sends = each.on.which == Fact::Sendable ||
                         each.on.which == Fact::SendableMember;
      const std::string name = "'" + nameOf(*each.on.record) + "'";
      // Amendment 73: a class that the unit only names.
      if (!each.on.record->hasDefinition())
        unit.reliedClasses.push_back(
            {.subject = sends ? "thread-send" : "thread-share",
             .key = keyOf(each.on) + "\tnamed",
             .place = placeIn(ast, each.at),
             .message = (sends ? "threads are given the owner of a "
                               : "threads share a ") +
                        name + " here"});
      unit.reliedClasses.push_back(
          {.subject = sends ? "thread-send" : "thread-share",
           .key = keyOf(each.on),
           .place = placeIn(ast, each.at),
           .message = (sends ? "threads are given the owner of a "
                             : "threads share a ") +
                      name + " here, which may be of a class derived from it"});
    }
    kinds.forEachDefined([&](const clang::CXXRecordDecl &record) {
      const clang::QualType type = ast.getCanonicalTagType(&record);
      std::string parts;
      for (const Fact which : CxxKinds::AllFacts) {
        if (kinds.has(which, type))
          continue;
        const bool sends =
            which == Fact::Sendable || which == Fact::SendableMember;
        const clang::FieldDecl *member = sends || which == Fact::Shareable
                                             ? kinds.blocker(type, !sends)
                                             : kinds.thaws(type);
        parts += ';';
        parts += std::to_string(static_cast<unsigned>(which));
        if (member != nullptr)
          parts += member->getName();
      }
      if (!parts.empty())
        unit.unfitParts.try_emplace(record.getQualifiedNameAsString(),
                                    std::move(parts));
    });
    kinds.forEachUnfit([&](const CxxKinds::Leaned &on,
                           const clang::CXXRecordDecl &unfit) {
      const clang::QualType type = ast.getCanonicalTagType(&unfit);
      const bool sends =
          on.which == Fact::Sendable || on.which == Fact::SendableMember;
      const bool frozen = !sends && on.which != Fact::Shareable;
      const clang::FieldDecl *member =
          frozen ? kinds.thaws(type) : kinds.blocker(type, !sends);
      const std::string name = "'" + nameOf(unfit) + "'";
      const std::string field = member != nullptr
                                    ? "'" + member->getNameAsString() + "'"
                                    : "a member";
      std::string how =
          " could be changed by two threads with no lock; give the class a "
          "'std::mutex' member, or make the member a 'std::atomic'";
      if (sends)
        how = " leads to what another thread could change at the same time; "
              "own it, or share an object of a class that locks its members";
      else if (frozen)
        how = " is changed by its 'const' functions, with no lock; give the "
              "class a 'std::mutex' member, or make the member a "
              "'std::atomic'";
      unit.unfitClasses.push_back(
          {.subject = name + " is derived from '" + nameOf(*on.record) +
                      "', and is not safe to " + (sends ? "send" : "share"),
           .key = keyOf(on),
           .place = placeIn(ast, member != nullptr ? member->getLocation()
                                                   : unfit.getLocation()),
           .message = field + how});
    });
  }

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  [[nodiscard]] static bool shouldVisitTemplateInstantiations() { return true; }

  /// Nothing a system header declares is the unit's own: its functions are
  /// not checked and its classes not listed, so the walk does not enter
  /// it (the standard library and its instantiations are most of a unit).
  bool TraverseDecl(clang::Decl *declaration) {
    if (declaration != nullptr &&
        !llvm::isa<clang::TranslationUnitDecl>(declaration) &&
        isLibrary(*declaration))
      return true;
    return clang::RecursiveASTVisitor<CxxUnit>::TraverseDecl(declaration);
  }

  /// (What a generic lambda became is in no declaration that a walk comes to.)
  bool VisitLambdaExpr(clang::LambdaExpr *lambda) {
    if (const clang::FunctionTemplateDecl *made =
            lambda->getDependentCallOperator())
      for (clang::FunctionDecl *instance : made->specializations())
        TraverseDecl(instance);
    return true;
  }

  bool VisitFunctionDecl(clang::FunctionDecl *function) {
    if (function->isDependentContext() || function->isImplicit() ||
        isLibrary(*function))
      return true;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(function);
    if (method != nullptr && method->getParent()->isLambda()) {
      if (function->doesThisDeclarationHaveABody())
        nameAs(*function, isSafe(*function));
      return true;
    }
    // As a class's bounds, a function's matter to safe code only.
    if (isSafe(*function))
      agree(*function);
    if (!function->doesThisDeclarationHaveABody() || function->isDefaulted()) {
      table(*function, false, unit.fast);
      return true;
    }
    const bool safe = isSafe(*function);
    const std::size_t index = define(*function, safe);
    usedBounds = false;
    // RFC 0049 §1: whose code the errors are in.
    const SafeUnit::Definition &definition = unit.definitions[index];
    const ErrorOwner owner{.name = definition.name,
                           .file = definition.file,
                           .line = definition.line,
                           .global = false,
                           .surveyed = !safe,
                           .function = function};
    if (!safe && unit.survey && definition.tier == "guarded") {
      bounds.owner(&owner);
      agree(*function);
      survey(*function);
      bounds.owner(nullptr);
    }
    if (safe)
      bounds.owner(&owner);
    const bool settled = !safe || check(*function);
    bounds.owner(nullptr);
    if (!settled)
      unit.definitions[index].tier = "unsettled";
    nameAs(*function, safe && settled);
    // RFC 0048 §2: in a fast unit every safe function is checked against
    // what it holds, and every other function of the unit with a pointer
    // states what it hands safe code.
    table(*function, safe && settled && (usedBounds || unit.fast),
          !safe && unit.fast);
    if (safe && settled && unit.foundBounds && (usedBounds || unit.fast))
      lambdasOf(*function);
    return true;
  }

  /// RFC 0056 §2: the lambdas written in a safe function are checked with
  /// it (the walk does not visit their call operators), and a pointer one
  /// captured has a found bound only if its body is compiled as the
  /// function's is: against what it holds, with the bounds it needs asked
  /// for where they arrive.
  void lambdasOf(const clang::FunctionDecl &function) {
    std::vector<const clang::LambdaExpr *> lambdas;
    collectLambdas(function, lambdas);
    const auto safeBody = [&](const clang::FunctionDecl &call) {
      if (!call.hasBody() || !isSafe(call))
        return;
      nameAs(call, true);
      table(call, true, false);
    };
    for (const clang::LambdaExpr *lambda : lambdas) {
      if (const clang::FunctionTemplateDecl *generic =
              lambda->getDependentCallOperator()) {
        for (const clang::FunctionDecl *instance : generic->specializations())
          safeBody(*instance);
      } else if (const clang::CXXMethodDecl *call = lambda->getCallOperator()) {
        safeBody(*call);
      }
    }
  }

  /// RFC 0046 §4: a global, a static member or a `static` local the unit
  /// defines, in safe code.
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (!kinds.threadRules || !variable->hasGlobalStorage() ||
        llvm::isa<clang::ParmVarDecl>(variable) ||
        hasAnnotate(*variable, GuardedAnnotation) ||
        variable->isThisDeclarationADefinition() ==
            clang::VarDecl::DeclarationOnly ||
        variable->getDeclContext()->isDependentContext() ||
        isLibrary(*variable))
      return true;
    const clang::PresumedLoc at =
        ast.getSourceManager().getPresumedLoc(variable->getLocation());
    const ErrorOwner owner{.name = variable->getQualifiedNameAsString(),
                           .file = at.isValid() ? at.getFilename() : "",
                           .line = at.isValid() ? at.getLine() : 0,
                           .global = true,
                           .surveyed = !safeGlobal(*variable),
                           .function = nullptr};
    if (!owner.surveyed) {
      bounds.owner(&owner);
      rules.global(*variable, variable->getLocation());
      initializer(*variable);
      bounds.owner(nullptr);
      return true;
    }
    // RFC 0047 §7: a global of code that is not safe yet, as if it were.
    if (!unit.survey)
      return true;
    bounds.owner(&owner);
    CxxRules(ast, kinds, report).global(*variable, variable->getLocation());
    bounds.owner(nullptr);
    return true;
  }

  bool VisitCXXRecordDecl(clang::CXXRecordDecl *record) {
    if (record->isThisDeclarationADefinition() && !record->isLambda() &&
        !record->isDependentContext() && !isLibrary(*record) &&
        listed.insert(record->getCanonicalDecl()).second) {
      listFields(*record);
      // A class's bounds matter to safe code only: a guarded unit keeps
      // compiling whatever its classes say, as a C unit does.
      if (isSafe(*record))
        checkClass(*record, rules);
      else if (unit.survey && surveyed(*record))
        surveyClass(*record);
      implicitMembers(*record);
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  clang::ASTContext &ast;
  bool unitSafe;
  SafeUnit &unit;
  const RuleReport &report;
  const BoundsRules &bounds;
  CxxKinds kinds;
  CxxRules rules;
  /// RFC 0047 §1.2: the function `check` just checked uses bounds.
  bool usedBounds = false;
  std::set<std::pair<std::string, unsigned>> defined;
  llvm::DenseSet<const clang::CXXRecordDecl *> listed;
  clang::ASTNameGenerator names;
  TrustedCalls trusted;
  NodeReads nodeReads;

  /// RFC 0045 §4: the symbols `function` is emitted under, as safe code or
  /// as the unit's other code.
  void nameAs(const clang::FunctionDecl &function, bool safe) {
    // RFC 0051 §2: every safe function's code is defined, in either mode.
    if (safe)
      symbolsOf(function, names, unit.definedSafe);
    if (!unit.fast)
      return;
    symbolsOf(function, names, safe ? unit.cxxSafe : unit.cxxOther);
    if (const auto *destructor =
            llvm::dyn_cast<clang::CXXDestructorDecl>(&function);
        destructor != nullptr && CxxKinds::aliased(destructor->getParent())) {
      llvm::StringSet<> symbols;
      symbolsOf(function, names, symbols);
      const auto bytes =
          ast.getASTRecordLayout(destructor->getParent()).getNonVirtualSize();
      for (const auto &symbol : symbols)
        unit.clearedAtEnd[symbol.getKey()] =
            static_cast<std::uint64_t>(bytes.getQuantity());
    }
  }

  /// The rules over what a class says of its members.
  void checkClass(const clang::CXXRecordDecl &record, CxxRules &by) {
    bounds.checkRecord(record);
    aliasedOwns(record);
    for (const clang::FieldDecl *field : record.fields()) {
      by.run(*field);
      memberInitializer(*field);
      keptDefault(record, *field);
      checkDefaultView(ast, kinds, record, *field, report);
    }
    defaults(record);
  }

  /// RFC 0053, amendment 226: the default initializers of the members of
  /// `record` run one after the other wherever an object of it is made. Each
  /// constructor that the program wrote is checked with them; for a class with
  /// none, one that runs them all is.
  void defaults(const clang::CXXRecordDecl &record) {
    llvm::SmallVector<clang::CXXCtorInitializer *, 4> inits;
    std::vector<const clang::LambdaExpr *> lambdas;
    for (clang::FieldDecl *field : record.fields()) {
      clang::Expr *init = field->getInClassInitializer();
      if (init == nullptr || init->isValueDependent() || field->isInvalidDecl())
        continue;
      const clang::SourceLocation at = field->getLocation();
      inits.push_back(
          new (ast) clang::CXXCtorInitializer(ast, field, at, at, init, at));
      collectLambdas(init, lambdas);
    }
    (void)flows(lambdas);
    if (inits.empty() ||
        llvm::any_of(record.ctors(), [](const clang::CXXConstructorDecl *each) {
          return each->isUserProvided() && !each->isCopyOrMoveConstructor();
        }))
      return;
    const clang::SourceLocation at = record.getLocation();
    // (The context that a declaration is made in is one that may be changed.)
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto *context = const_cast<clang::CXXRecordDecl *>(&record);
    const clang::DeclarationNameInfo name(
        ast.DeclarationNames.getCXXConstructorName(
            ast.getCanonicalTagType(context)),
        at);
    auto *made = clang::CXXConstructorDecl::Create(
        ast, context, at, name, ast.getFunctionType(ast.VoidTy, {}, {}),
        nullptr, clang::ExplicitSpecifier(), /*UsesFPIntrin=*/false,
        /*isInline=*/true, /*isImplicitlyDeclared=*/false,
        clang::ConstexprSpecKind::Unspecified);
    auto **stored = new (ast) clang::CXXCtorInitializer *[inits.size()];
    llvm::copy(inits, stored);
    made->setNumCtorInitializers(static_cast<unsigned>(inits.size()));
    made->setCtorInitializers(stored);
    made->setBody(clang::CompoundStmt::Create(
        ast, {}, clang::FPOptionsOverride(), at, at));
    kinds.defaults[record.getCanonicalDecl()] = made;
    (void)flow(*made, *made->getBody(), nullptr);
  }

  /// RFC 0047 §7: the same over a class of code that is not safe yet, whose
  /// errors the checker counts.
  void surveyClass(const clang::CXXRecordDecl &record) {
    const clang::PresumedLoc at =
        ast.getSourceManager().getPresumedLoc(record.getLocation());
    const ErrorOwner owner{.name = record.getQualifiedNameAsString(),
                           .file = at.isValid() ? at.getFilename() : "",
                           .line = at.isValid() ? at.getLine() : 0,
                           .global = false,
                           .surveyed = true,
                           .function = nullptr};
    bounds.owner(&owner);
    CxxRules fresh(ast, kinds, report);
    checkClass(record, fresh);
    bounds.owner(nullptr);
  }

  /// The members the compiler writes for a class of the unit, which run as
  /// its own code: safe for a safe class.
  void implicitMembers(const clang::CXXRecordDecl &record) {
    const bool safe = isSafe(record);
    for (const clang::CXXMethodDecl *method : record.methods())
      if ((method->isImplicit() || method->isDefaulted()) &&
          method->isDefined() && !method->isDeleted())
        nameAs(*method, safe);
    if (!safe || !unit.fast)
      return;
    for (const clang::FieldDecl *field : record.fields())
      trusted.members(field->getType());
    for (const clang::CXXBaseSpecifier &base : record.bases())
      trusted.members(base.getType());
  }

  /// RFC 0052 §5.3 (D6): a callable a member's default initializer makes
  /// is kept by the member, and captures no reference, `this` or pointer.
  void keptDefault(const clang::CXXRecordDecl &record,
                   const clang::FieldDecl &field) {
    if (!field.hasInClassInitializer() || !kinds.holdsErased(field.getType()) ||
        kinds.holdsThread(field.getType()))
      return;
    llvm::SmallVector<const clang::LambdaExpr *, 2> lambdas;
    lambdasUnder(field.getInClassInitializer(), lambdas);
    for (const clang::LambdaExpr *lambda : lambdas)
      keptDefault(record, field, *lambda);
  }

  /// The lambdas written in `statement`, not in the body of one.
  static void
  lambdasUnder(const clang::Stmt *statement,
               llvm::SmallVectorImpl<const clang::LambdaExpr *> &lambdas) {
    if (statement == nullptr)
      return;
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement)) {
      lambdas.push_back(lambda);
      return;
    }
    for (const clang::Stmt *child : statement->children())
      lambdasUnder(child, lambdas);
  }

  void keptDefault(const clang::CXXRecordDecl &record,
                   const clang::FieldDecl &field,
                   const clang::LambdaExpr &made) {
    const clang::LambdaExpr *lambda = &made;
    if (keptInOwnMember(ast, kinds, made, field, report))
      return;
    const std::string what = kinds.keptCapture(*lambda);
    if (what.empty())
      return;
    const bool pins = kinds.keptCapture(*lambda, /*own=*/true).empty() &&
                      kinds.wouldOwn(record).contains(&field);
    report(field.getLocation(), "escape",
           "the callable that initializes '" + field.getNameAsString() +
               "' is kept by it and captures " + what,
           lambda->getBeginLoc(),
           pins ? kinds.pin(record, field.getLocation())
                : CxxKinds::keptFix(what == "'this'" &&
                                        CxxKinds::sharesFromThis(&record),
                                    what == "'this'" ? record.getNameAsString()
                                                     : std::string()));
  }

  /// RFC 0047 §5.2 (K): an aliased class owns no storage that changes type
  /// in place, but a string's characters.
  void aliasedOwns(const clang::CXXRecordDecl &record) {
    if (!CxxKinds::aliased(&record))
      return;
    const auto refuse = [&](clang::SourceLocation at, const std::string &what,
                            clang::QualType type) {
      // (A `std::function` or a `std::any` may hide what it holds.)
      const std::string shared =
          kinds.holdsErased(type)
              ? std::string()
              : "keep it in a 'std::shared_ptr<const " + shownType(type, ast) +
                    ">', in which a change puts a new one; or ";
      report(
          at, "owner-path",
          "'" + record.getNameAsString() + "' is WEAVEC_ALIASED and owns " +
              what + ", whose contents change type in place",
          at,
          shared +
              "drop WEAVEC_ALIASED, share the object by 'std::shared_ptr', "
              "and put what changes in a 'weavec::cell<...>' (weavec/cell.h), "
              "whose write() checks when it runs; or change '" +
              record.getNameAsString() + "' only from what owns it");
    };
    for (const clang::FieldDecl *field : record.fields())
      if (kinds.switchesAny(field->getType())) {
        refuse(field->getLocation(), "'" + field->getNameAsString() + "'",
               field->getType());
        return;
      }
    for (const clang::CXXBaseSpecifier &base : record.bases())
      if (!CxxKinds::aliased(base.getType()->getAsCXXRecordDecl()) &&
          kinds.switchesAny(base.getType())) {
        refuse(base.getBeginLoc(),
               "its base '" + shownType(base.getType(), ast) + "'",
               base.getType());
        return;
      }
  }

  /// RFC 0047 §1.1: every declaration of a function, and every function
  /// that overrides a virtual one, gives the same bounds.
  void agree(const clang::FunctionDecl &function) {
    const auto differs = [&](const clang::FunctionDecl &other) {
      return !bounds.tableOf(function).sameBounds(bounds.tableOf(other));
    };
    if (const clang::FunctionDecl *previous = function.getPreviousDecl();
        previous != nullptr && !isLibrary(*previous) && differs(*previous))
      kinds.want(function.getLocation(), {.kind = Want::Kind::Agree,
                                          .declaration = previous,
                                          .expression = nullptr,
                                          .keeper = nullptr,
                                          .subjects = {&function}});
    if (const clang::FunctionDecl *previous = function.getPreviousDecl();
        previous != nullptr && !isLibrary(*previous) && differs(*previous))
      report(function.getLocation(), "bad-annotation",
             "this declaration of '" + function.getNameAsString() +
                 "' gives its pointers other bounds than an earlier one",
             previous->getLocation(),
             "write the same bounds on every declaration of '" +
                 function.getNameAsString() + "', as here");
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function))
      for (const clang::CXXMethodDecl *base : method->overridden_methods())
        if (differs(*base)) {
          kinds.want(function.getLocation(), {.kind = Want::Kind::Agree,
                                              .declaration = base,
                                              .expression = nullptr,
                                              .keeper = nullptr,
                                              .subjects = {&function}});
          report(function.getLocation(), "bad-annotation",
                 "'" + function.getNameAsString() + "' overrides '" +
                     base->getQualifiedNameAsString() + "' with other bounds",
                 base->getLocation(),
                 "give an override the bounds of the function it overrides, "
                 "as here");
          break;
        }
  }

  /// RFC 0047 §1.4: whether a declaration of `function` gives a pointer a
  /// bound.
  [[nodiscard]] bool declaresBounds(const clang::FunctionDecl &function) const {
    const FunctionBounds table = bounds.tableOf(function);
    return table.result.bounded() ||
           llvm::any_of(table.parameters, [](const PointerBounds &parameter) {
             return parameter.bounded();
           });
  }

  /// RFC 0048 §7: whether a function takes or returns a pointer, whose
  /// bounds a fast unit's safe callers believe of its result.
  [[nodiscard]] static bool handsPointers(const clang::FunctionDecl &function) {
    return function.getReturnType()->isPointerType() ||
           llvm::any_of(function.parameters(),
                        [](const clang::ParmVarDecl *parameter) {
                          return parameter->getType()->isPointerType();
                        });
  }

  /// RFC 0047 §1.4: the bounds the guard passes read, by the symbols the
  /// function is emitted under: of each function the unit declares with a
  /// bound, and of each safe function that uses bounds, which the passes
  /// check. A member function's object is its first parameter there.
  void table(const clang::FunctionDecl &function, bool safe, bool other) {
    if (!safe && !declaresBounds(function) &&
        !(other && handsPointers(function)))
      return;
    FunctionBounds entry = bounds.tableOf(function);
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
        method != nullptr && method->isImplicitObjectMemberFunction()) {
      const auto shift = [](PointerBounds &given) {
        if (given.count >= 0)
          ++given.count;
        if (given.end >= 0)
          ++given.end;
      };
      for (PointerBounds &parameter : entry.parameters)
        shift(parameter);
      shift(entry.result);
      // RFC 0048 §4: `this`, which WEAVEC_ESCAPES after the parameter list
      // says the function keeps.
      entry.parameters.insert(
          entry.parameters.begin(),
          PointerBounds{.escapes =
                            hasAnnotation(annotationsOf(method->getType(), ast),
                                          EscapesAnnotation)});
    }
    // RFC 0047 amendments 3 and 17, in a checked unit: a pointer without a
    // bound is checked by its guards, not at the entry or the return, and a
    // string is not scanned at the entry, the return or a call. RFC 0048
    // §2, §3: a fast unit believes both, since an end is not a plain
    // pointer there (`call-args`) and a string is checked where it is
    // stepped.
    const auto guardedOnly = [](PointerBounds &given) {
      given.pointeeSize = 0;
      if (given.kind == PointerBounds::Kind::NullTerminated) {
        given.kind = PointerBounds::Kind::None;
        given.guarded = true;
      }
    };
    if (!unit.fast) {
      for (PointerBounds &parameter : entry.parameters)
        guardedOnly(parameter);
      guardedOnly(entry.result);
    }
    entry.safe = safe;
    llvm::StringSet<> symbols;
    symbolsOf(function, names, symbols);
    for (const auto &symbol : symbols) {
      const auto [found, inserted] =
          unit.functions.try_emplace(symbol.getKey(), entry);
      if (!inserted)
        found->second.safe = found->second.safe || safe;
    }
  }

  /// §1: what the function or the classes around it say, else the unit.
  [[nodiscard]] bool isSafe(const clang::FunctionDecl &function) const {
    if (hasAnnotate(function, UnsafeAnnotation) ||
        function.hasAttr<clang::NoSanitizeAttr>() ||
        function.hasAttr<clang::DisableSanitizerInstrumentationAttr>())
      return false;
    return isSafe(static_cast<const clang::DeclContext &>(function));
  }

  /// The same for a class's own code (its members' default initializers).
  [[nodiscard]] bool isSafe(const clang::DeclContext &inner) const {
    clang::SourceLocation at;
    for (const clang::DeclContext *context = &inner; context != nullptr;
         context = context->getParent()) {
      const auto *declaration = llvm::dyn_cast<clang::Decl>(context);
      if (declaration == nullptr ||
          !llvm::isa<clang::FunctionDecl, clang::CXXRecordDecl>(declaration))
        continue;
      if (at.isInvalid())
        at = declaration->getLocation();
      if (hasAnnotate(*declaration, SafeAnnotation))
        return true;
      if (hasAnnotate(*declaration, GuardedAnnotation))
        return false;
    }
    // RFC 0047 §6: a file that says WEAVEC_SAFE_FILE.
    return unitSafe || inSafeFile(unit, ast.getSourceManager(), at);
  }

  /// A variable's declarations are safe code: its function's or class's,
  /// or, at namespace scope, the unit's or its file's (RFC 0047 §6).
  [[nodiscard]] bool safeGlobal(const clang::VarDecl &variable) const {
    const clang::DeclContext *context = variable.getDeclContext();
    if (context->isFunctionOrMethod() || context->isRecord())
      return isSafe(*context);
    return unitSafe ||
           inSafeFile(unit, ast.getSourceManager(), variable.getLocation());
  }

  [[nodiscard]] static bool unsafe(const clang::FunctionDecl &function) {
    return hasAnnotate(function, UnsafeAnnotation) ||
           function.hasAttr<clang::NoSanitizeAttr>() ||
           function.hasAttr<clang::DisableSanitizerInstrumentationAttr>();
  }

  /// §12: the function's tier, for the ledger. Its index in the list.
  std::size_t define(const clang::FunctionDecl &function, bool safe) {
    const clang::PresumedLoc at =
        ast.getSourceManager().getPresumedLoc(function.getLocation());
    std::string name = function.getQualifiedNameAsString();
    const unsigned line = at.isValid() ? at.getLine() : 0;
    if (!defined.emplace(name, line).second)
      for (std::size_t i = 0; i < unit.definitions.size(); ++i)
        if (unit.definitions[i].name == name &&
            unit.definitions[i].line == line)
          return i;
    const char *tier = "guarded";
    if (safe)
      tier = "safe";
    else if (unsafe(function))
      tier = "unsafe";
    unit.definitions.push_back(
        {.name = std::move(name),
         .tier = tier,
         .file = at.isValid() ? at.getFilename() : "",
         .line = line,
         .owns = false,
         .starts = 0,
         .locks = false,
         .sends = false,
         .handlers = safe ? 0 : countHandlers(function),
         .adapter = !safe && convertsAndCalls(function)});
    threadFacts(function, unit.definitions.back());
    return unit.definitions.size() - 1;
  }

  /// RFC 0046 §12: the thread starts a function makes, whether it uses a
  /// lock or a guard object, and whether a parameter is WEAVEC_SENDS: what
  /// the audit lists of functions that are not safe.
  void threadFacts(const clang::FunctionDecl &function,
                   SafeUnit::Definition &definition) {
    definition.sends = llvm::any_of(
        function.parameters(), [&](const clang::ParmVarDecl *parameter) {
          return hasAnnotation(annotationsOf(parameter->getType(), ast),
                               SendsAnnotation);
        });
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr)
        return;
      if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement)) {
        definition.locks |= CxxKinds::lockClass(expression->getType()) ||
                            CxxKinds::guardClass(expression->getType());
        if (kinds.startOf(*expression))
          ++definition.starts;
      }
      // A C function that starts a thread (`pthread_create`).
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement))
        if (const clang::FunctionDecl *callee = call->getDirectCallee();
            callee != nullptr && callee->isExternC() &&
            callee->getIdentifier() != nullptr)
          if (const auto row = libraryRowOf(*callee, call->getNumArgs());
              row.has_value() && row->entry->spawns)
            ++definition.starts;
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(function.getBody(), visit);
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
      for (const clang::CXXCtorInitializer *initializer : constructor->inits())
        if (initializer->isWritten())
          visit(initializer->getInit(), visit);
  }

  /// RFC 0046 amendment 26: what makes a global (a static local's is its
  /// function's) is code of its own: a function that declares it, checked as
  /// any other.
  void initializer(clang::VarDecl &variable) {
    if (!variable.hasInit() || variable.isStaticLocal() ||
        variable.getInit()->isValueDependent())
      return;
    rules.run(*variable.getInit());
    rules.runGlobal(variable);
    initialized(variable);
  }

  /// A member's default initializer, which any constructor may run: what the
  /// member is made to point into outlives the constructor.
  void memberInitializer(const clang::FieldDecl &field) {
    clang::Expr *init = field.getInClassInitializer();
    if (init == nullptr || init->isValueDependent() ||
        !kinds.tracked(field.getType()) || kinds.holdsErased(field.getType()))
      return;
    clang::VarDecl *made = clang::VarDecl::Create(
        ast, ast.getTranslationUnitDecl(), field.getLocation(),
        field.getLocation(), field.getIdentifier(), field.getType(),
        field.getTypeSourceInfo(), clang::SC_Static);
    made->setTSCSpec(clang::TSCS_thread_local);
    made->setInit(init);
    initialized(*made);
  }

  void initialized(clang::VarDecl &variable) {
    clang::DeclContext *context = ast.getTranslationUnitDecl();
    const clang::SourceLocation at = variable.getLocation();
    clang::FunctionDecl *made = clang::FunctionDecl::Create(
        ast, context, at, at, variable.getDeclName(),
        ast.getFunctionType(ast.VoidTy, {}, {}), nullptr, clang::SC_Static);
    clang::Stmt *declares = new (ast) clang::DeclStmt(
        clang::DeclGroupRef(&variable), at, variable.getEndLoc());
    made->setBody(clang::CompoundStmt::Create(
        ast, declares, clang::FPOptionsOverride(), at, variable.getEndLoc()));
    kept(*made);
    (void)flows(*made);
  }

  /// RFC 0048 §4, and the lines it reports, which the flow leaves out.
  void kept(const clang::FunctionDecl &function) {
    const RuleReport noted =
        [&](clang::SourceLocation at, llvm::StringRef id, llvm::StringRef what,
            clang::SourceLocation noteAt, llvm::StringRef note) {
          kinds.keptAt.insert(kinds.lineOf(at));
          report(at, id, what, noteAt, note);
        };
    keptAddresses(ast, function, true, &noted, kinds.fixes);
  }

  /// The rules for one function and the lambdas written in it. Whether
  /// every dataflow settled.
  bool check(const clang::FunctionDecl &function) {
    const clang::Stmt *body = function.getBody();
    if (body == nullptr)
      return true;
    rules.run(function);
    kept(function);
    usedBounds = bounds.check(function) || declaresBounds(function);
    if (kinds.threadRules)
      threadGlobals(function);
    if (unit.fast)
      // The visitor takes what it walks as changeable; it changes nothing.
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      trusted.walk(const_cast<clang::FunctionDecl &>(function));
    nodeReads.add(function, [&](const clang::CXXConstructorDecl &made) {
      if (unit.fast)
        trusted.madeView(made);
    });
    checkIterators(
        ast, function,
        [&](clang::SourceLocation at, llvm::StringRef id, llvm::StringRef what,
            llvm::StringRef note) { report(at, id, what, at, note); },
        [&](const clang::FunctionDecl &within, const clang::CallExpr &call,
            bool element) { nodeReads.read(within, call, element); });
    return flows(function);
  }

  /// The dataflow of one function; what waits while it runs (RFC 0068,
  /// amendment 5).
  bool flow(const clang::FunctionDecl &function, const clang::Stmt &body,
            const clang::LambdaExpr *lambda) {
    // RFC 0073 §1.
    if (llvm::isa<clang::CoroutineBodyStmt>(body) &&
        !CxxKinds::ownsCoroutine(function.getReturnType())) {
      report(function.getLocation(), rule::NotModeled,
             "a coroutine is not checked if its return type does not own it",
             function.getLocation(),
             "return a class that keeps the 'std::coroutine_handle' of its "
             "promise and destroys it ('weavec::task', 'weavec::generator'): "
             "nothing says how long this one uses what it was given");
      return true;
    }
    kinds.waiting = 0;
    const bool settled =
        checkCxxFlow(ast, kinds, function, body, lambda, report);
    if (kinds.waiting != 0 && unit.fast) {
      llvm::StringSet<> symbols;
      symbolsOf(function, names, symbols);
      for (const auto &symbol : symbols)
        unit.cxxWaiting[symbol.getKey()] |= kinds.waiting;
    }
    return settled;
  }

  /// The dataflow of a function and of the lambdas written in it.
  bool flows(const clang::FunctionDecl &function) {
    const clang::Stmt *body = function.getBody();
    const bool settled = flow(function, *body, nullptr);
    std::vector<const clang::LambdaExpr *> lambdas;
    collectLambdas(function, lambdas);
    return flows(lambdas) && settled;
  }
  bool flows(const std::vector<const clang::LambdaExpr *> &lambdas) {
    bool settled = true;
    for (const clang::LambdaExpr *lambda : lambdas) {
      if (const clang::FunctionTemplateDecl *generic =
              lambda->getDependentCallOperator()) {
        for (const clang::FunctionDecl *instance : generic->specializations())
          if (instance->hasBody())
            settled &= flow(*instance, *instance->getBody(), lambda);
      } else if (const clang::CXXMethodDecl *call = lambda->getCallOperator();
                 call != nullptr && call->hasBody()) {
        settled &= flow(*call, *call->getBody(), lambda);
      }
    }
    return settled;
  }

  bool surveying = false;
  std::shared_ptr<CalleeFacts> surveyedCallees;

  /// Whether a survey looks at the function: nothing says that it is not to
  /// be safe.
  [[nodiscard]] static bool surveyed(const clang::FunctionDecl &function) {
    return !hasAnnotate(function, UnsafeAnnotation) &&
           !function.hasAttr<clang::NoSanitizeAttr>() &&
           !function.hasAttr<clang::DisableSanitizerInstrumentationAttr>() &&
           surveyed(static_cast<const clang::DeclContext &>(function));
  }
  /// Nor of what is written in `inner`, a function or a class.
  [[nodiscard]] static bool surveyed(const clang::DeclContext &inner) {
    for (const clang::DeclContext *context = &inner; context != nullptr;
         context = context->getParent())
      if (llvm::isa<clang::FunctionDecl, clang::CXXRecordDecl>(context) &&
          hasAnnotate(*llvm::cast<clang::Decl>(context), GuardedAnnotation))
        return false;
    return true;
  }

  /// RFC 0047 §7: the rules over a function that is not safe, whose errors
  /// the checker counts; nothing else of the unit changes.
  void survey(const clang::FunctionDecl &function) {
    const clang::Stmt *body = function.getBody();
    if (body == nullptr || (llvm::isa<clang::CoroutineBodyStmt>(body) &&
                            !CxxKinds::ownsCoroutine(function.getReturnType())))
      return;
    // (What its callees do is read as it will be once they are safe too.)
    surveying = true;
    std::swap(kinds.callees, surveyedCallees);
    const llvm::scope_exit restore([&] {
      surveying = false;
      std::swap(kinds.callees, surveyedCallees);
    });
    CxxRules fresh(ast, kinds, report);
    fresh.run(function);
    kept(function);
    (void)bounds.check(function);
    (void)checkCxxFlow(ast, kinds, function, *body, nullptr, report);
    std::vector<const clang::LambdaExpr *> lambdas;
    collectLambdas(function, lambdas);
    for (const clang::LambdaExpr *lambda : lambdas)
      if (const clang::CXXMethodDecl *call = lambda->getCallOperator();
          call != nullptr && call->hasBody() &&
          lambda->getDependentCallOperator() == nullptr)
        (void)checkCxxFlow(ast, kinds, *call, *call->getBody(), lambda, report);
  }

  /// The lambdas written in `function`, and in what its members are made from.
  static void collectLambdas(const clang::FunctionDecl &function,
                             std::vector<const clang::LambdaExpr *> &lambdas) {
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
      for (const clang::CXXCtorInitializer *each : constructor->inits())
        if (each->isWritten())
          collectLambdas(each->getInit(), lambdas);
    collectLambdas(function.getBody(), lambdas);
  }
  static void collectLambdas(const clang::Stmt *statement,
                             std::vector<const clang::LambdaExpr *> &lambdas) {
    if (statement == nullptr)
      return;
    if (const auto *lambda = llvm::dyn_cast<clang::LambdaExpr>(statement)) {
      lambdas.push_back(lambda);
      collectLambdas(lambda->getBody(), lambdas);
    }
    for (const clang::Stmt *child : statement->children())
      collectLambdas(child, lambdas);
  }

  [[nodiscard]] static bool sharedConst(clang::QualType type) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            type->getAsCXXRecordDecl());
    if (specialization == nullptr ||
        specialization->getTemplateArgs().size() == 0)
      return false;
    const clang::TemplateArgument &first = specialization->getTemplateArgs()[0];
    return first.getKind() == clang::TemplateArgument::Type &&
           first.getAsType().isConstQualified();
  }

  /// §12: each member of the unit's classes that owns, borrows, refers,
  /// shares or erases.
  void listFields(const clang::CXXRecordDecl &record) {
    // RFC 0046 §12: the class, and the members its lock guards.
    const clang::PresumedLoc where =
        ast.getSourceManager().getPresumedLoc(record.getLocation());
    const clang::QualType self = ast.getCanonicalTagType(&record);
    unit.fields.push_back({.record = record.getQualifiedNameAsString(),
                           .field = "",
                           .kind = "class",
                           .file = where.isValid() ? where.getFilename() : "",
                           .line = where.isValid() ? where.getLine() : 0,
                           .sendable = kinds.sendable(self),
                           .shareable = kinds.shareable(self)});
    // RFC 0047 §8.
    if (CxxKinds::aliased(&record))
      unit.fields.push_back({.record = record.getQualifiedNameAsString(),
                             .field = "",
                             .kind = "aliased",
                             .file = where.isValid() ? where.getFilename() : "",
                             .line = where.isValid() ? where.getLine() : 0,
                             .sendable = false,
                             .shareable = false});
    const LockedClass &locked = kinds.lockedClass(record);
    for (const clang::FieldDecl *field : record.fields()) {
      const char *kind = nullptr;
      if (field == locked.lock)
        kind = "lock";
      else if (locked.locked.contains(field))
        kind = "locked";
      else if (locked.threads.contains(field))
        kind = "thread";
      if (kind == nullptr)
        continue;
      const clang::PresumedLoc at =
          ast.getSourceManager().getPresumedLoc(field->getLocation());
      unit.fields.push_back({.record = record.getQualifiedNameAsString(),
                             .field = field->getNameAsString(),
                             .kind = kind,
                             .file = at.isValid() ? at.getFilename() : "",
                             .line = at.isValid() ? at.getLine() : 0,
                             .sendable = false,
                             .shareable = false});
    }
    for (const clang::FieldDecl *field : record.fields()) {
      clang::QualType type = field->getType();
      while (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      const clang::CXXRecordDecl *of = type->getAsCXXRecordDecl();
      const char *kind = nullptr;
      if (type->isFunctionPointerType())
        continue;
      const auto annotations = annotationsOf(field->getType(), ast);
      if (type->isReferenceType() || kinds.viewClass(of) ||
          (type->isPointerType() &&
           hasAnnotation(annotations, BorrowedAnnotation)))
        kind = "borrowed";
      else if (type->isPointerType() &&
               llvm::any_of(annotations, [](const TypeAnnotation &each) {
                 return each.name != EscapesAnnotation;
               }))
        // RFC 0047 §8: a reference with a bound.
        kind = "counted";
      else if (type->isPointerType())
        kind = "reference";
      else if (kinds.erased(type))
        kind = "erased";
      else if (CxxKinds::shared(of))
        // A shared object that is const is changed by no holder.
        kind = sharedConst(type) ? "owner" : "shared";
      else if (kinds.holdsOwners(type))
        kind = "owner";
      if (kind == nullptr)
        continue;
      const clang::PresumedLoc at =
          ast.getSourceManager().getPresumedLoc(field->getLocation());
      unit.fields.push_back({.record = record.getQualifiedNameAsString(),
                             .field = field->getNameAsString(),
                             .kind = kind,
                             .file = at.isValid() ? at.getFilename() : "",
                             .line = at.isValid() ? at.getLine() : 0,
                             .sendable = false,
                             .shareable = false});
      // RFC 0049 §8: a bound code outside the class can write.
      if (llvm::StringRef(kind) == "counted" &&
          (field->getAccess() != clang::AS_private || record.hasFriends()))
        unit.fields.push_back({.record = record.getQualifiedNameAsString(),
                               .field = field->getNameAsString(),
                               .kind = "writable",
                               .file = at.isValid() ? at.getFilename() : "",
                               .line = at.isValid() ? at.getLine() : 0,
                               .sendable = false,
                               .shareable = false});
    }
  }

  /// RFC 0046 §12: the globals of code that is not safe that a safe
  /// function names, which it trusts to be used as safe code would.
  void threadGlobals(const clang::FunctionDecl &function) {
    llvm::DenseSet<const clang::VarDecl *> seen;
    llvm::DenseSet<const clang::VarDecl *> followed;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr)
        return;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement))
        if (const auto *variable =
                llvm::dyn_cast<clang::VarDecl>(named->getDecl());
            variable != nullptr && variable->hasGlobalStorage() &&
            variable->getTLSKind() == clang::VarDecl::TLS_None &&
            !isLibrary(*variable) &&
            (hasAnnotate(*variable, GuardedAnnotation) ||
             (variable->getDefinition() != nullptr &&
              !safeGlobal(*variable->getDefinition()))) &&
            !(variable->getType().isConstQualified() &&
              kinds.frozen(variable->getType())) &&
            !kinds.shareable(variable->getType()) &&
            seen.insert(variable->getCanonicalDecl()).second) {
          const clang::PresumedLoc at =
              ast.getSourceManager().getPresumedLoc(named->getLocation());
          unit.fields.push_back({.record = function.getQualifiedNameAsString(),
                                 .field = variable->getNameAsString(),
                                 .kind = "thread-global",
                                 .file = at.isValid() ? at.getFilename() : "",
                                 .line = at.isValid() ? at.getLine() : 0,
                                 .sendable = false,
                                 .shareable = false});
        }
      // What a `const` global points at is reached through it.
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement))
        if (const auto *variable =
                llvm::dyn_cast<clang::VarDecl>(named->getDecl());
            variable != nullptr && variable->hasGlobalStorage() &&
            variable->getType().isConstQualified() &&
            followed.insert(variable->getCanonicalDecl()).second)
          self(variable->getAnyInitializer(), self);
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(function.getBody(), visit);
  }
};

} // namespace

namespace {

/// RFC 0048 §4: what an address is an address in.
struct Origin {
  enum class Kind : std::uint8_t { Local, Parameter, This, Temporary };
  Kind kind = Kind::Local;
  const clang::VarDecl *variable = nullptr;
  bool operator<(const Origin &other) const {
    return std::tie(kind, variable) < std::tie(other.kind, other.variable);
  }
};

/// RFC 0048 §4, §5.1 (keptAddresses).
class Kept final : public CodeVisitor<Kept> {
public:
  Kept(clang::ASTContext &ast, const clang::FunctionDecl &function, bool safe,
       const RuleReport *report, FixPlanner *fixes)
      : ast(ast), function(function), safe(safe), report(report), fixes(fixes),
        early(report == nullptr) {}

  /// The parameters whose addresses the function keeps, nothing else.
  DeclSet<const clang::ParmVarDecl *> keptParameters() {
    DeclSet<const clang::ParmVarDecl *> found;
    collected = &found;
    run();
    collected = nullptr;
    return found;
  }

  void run() {
    // Every value a local pointer is given, before any is followed.
    localValues(function.getBody(), assigned);
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
      for (const clang::CXXCtorInitializer *initializer :
           constructor->inits()) {
        // A member or base whose constructor keeps its object keeps this
        // object's address (a default initializer is the constructor's).
        const clang::Expr *value = initial(*initializer);
        const clang::SourceLocation at = initializer->isWritten()
                                             ? initializer->getSourceLocation()
                                             : constructor->getLocation();
        if (const clang::CXXConstructorDecl *made = constructed(value);
            made != nullptr && keepsMade(made))
          kept({.kind = Origin::Kind::This}, at,
               "'" + made->getNameAsString() + "'");
        if (!initializer->isWritten() && value == initializer->getInit())
          continue;
        if (initializer->isAnyMemberInitializer() &&
            initializer->getAnyMember()->getType()->isPointerType() &&
            !borrowed(initializer->getAnyMember()) && safe) {
          keeper = initializer->getAnyMember();
          const llvm::SaveAndRestore<clang::QualType> as(storedAs,
                                                         keeper->getType());
          const llvm::SaveAndRestore<bool> made(inMade, true);
          keep(valueOrigins(value), at,
               "'" + initializer->getAnyMember()->getNameAsString() + "'");
          keeper = nullptr;
        }
        // A member or base constructed from an argument that it keeps.
        const llvm::SaveAndRestore<bool> made(inMade, makesPart(*value));
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        TraverseStmt(const_cast<clang::Expr *>(value));
      }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    TraverseStmt(const_cast<clang::Stmt *>(function.getBody()));
  }

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (collected != nullptr || !variable->hasLocalStorage() ||
        llvm::isa<clang::ParmVarDecl>(variable))
      return true;
    if (variable->getType()->isRecordType() && held(variable->getType()))
      noteFollowed(variable->getInit());
    if (keptType(variable->getType(), 0) ||
        keepsMade(constructed(variable->getInit())))
      place(*variable);
    return true;
  }

  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->getOpcode() != clang::BO_Assign || !op->getType()->isPointerType())
      return true;
    const clang::Expr *left = op->getLHS()->IgnoreParenImpCasts();
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(left);
    if (localPointer(left) != nullptr ||
        (member != nullptr && borrowed(member->getMemberDecl())))
      return true;
    if (member != nullptr &&
        llvm::isa<clang::CXXThisExpr>(member->getBase()->IgnoreParenImpCasts()))
      keeper = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (safe) {
      const llvm::SaveAndRestore<const clang::Expr *> into(storedIn, left);
      const llvm::SaveAndRestore<bool> follows(tracked, followed(left));
      const llvm::SaveAndRestore<bool> own(inOwn, inOwnLocal(left));
      const llvm::SaveAndRestore<bool> made(inMade, partOfThis(left));
      const llvm::SaveAndRestore<clang::QualType> as(storedAs, op->getType());
      keep(valueOrigins(op->getRHS()), op->getOperatorLoc(),
           "'" + spelled(left) + "'");
    }
    keeper = nullptr;
    return true;
  }

  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    // RFC 0069 §4: as the type of the pointer to the function says.
    for (unsigned i = 0; callee == nullptr && i < call->getNumArgs(); ++i)
      if (keptAt(*call, i, ast))
        keep(call->getArg(i)->getType()->isPointerType()
                 ? valueOrigins(call->getArg(i))
                 : objectOrigins(call->getArg(i)),
             call->getExprLoc(), "the function it is given to");
    // (RFC 0073 §4: what a coroutine yields stays where it is until its caller
    // is done with it.)
    if (callee == nullptr || yields(*call))
      return true;
    const bool member = objectArguments(*call) != 0;
    llvm::SaveAndRestore<const clang::Expr *> into(storedIn, nullptr);
    llvm::SaveAndRestore<bool> own(inOwn, false);
    llvm::SaveAndRestore<bool> same(onThis, false);
    // (A call within the initializer of a member that is made from it.)
    llvm::SaveAndRestore<bool> made(inMade, inMade && isLibrary(*callee));
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(callee);
        method != nullptr && method->isInstance()) {
      const clang::Expr *object = nullptr;
      if (member)
        object = call->getArg(0);
      else if (const auto *named =
                   llvm::dyn_cast<clang::CXXMemberCallExpr>(call))
        object = named->getImplicitObjectArgument();
      if (object != nullptr && keepsThis(*method) && !bodyLetsObject(*method)) {
        const llvm::SaveAndRestore<std::string> unless(
            letting,
            hasAnnotation(annotationsOf(method->getType(), ast),
                          EscapesAnnotation)
                ? ""
                : lettingHint(*method, "its object", "its parameter list"));
        keep(object->getType()->isPointerType() ? valueOrigins(object)
                                                : objectOrigins(object),
             call->getExprLoc(), "'" + method->getNameAsString() + "'");
      }
      if (isLibrary(*method))
        storedIn = object;
      onThis = object != nullptr && isThis(object);
      inOwn = storedIn != nullptr && inOwnLocal(storedIn);
      inMade = storedIn != nullptr && partOfThis(storedIn);
      if (inOwn)
        for (const clang::Expr *given : call->arguments())
          noteFollowed(given);
    }
    for (unsigned i = member ? 1 : 0, p = 0;
         i < call->getNumArgs() && p < callee->getNumParams(); ++i, ++p)
      argument(*callee, *callee->getParamDecl(p), *call->getArg(i),
               call->getExprLoc());
    return true;
  }

  /// The call of `yield_value` that a `co_yield` makes.
  static bool yields(const clang::CallExpr &call) {
    const auto *named = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call);
    const auto *promise =
        named == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::DeclRefExpr>(
                  named->getImplicitObjectArgument()->IgnoreParenImpCasts());
    return promise != nullptr && promise->getDecl()->isImplicit() &&
           named->getNumArgs() == 1;
  }

  /// A temporary whose constructor keeps it, or of an aliased class.
  bool VisitMaterializeTemporaryExpr(clang::MaterializeTemporaryExpr *made) {
    const clang::CXXConstructorDecl *constructor =
        constructed(made->getSubExpr());
    if (constructor == nullptr ||
        (!keepsMade(constructor) &&
         (!safe || !CxxKinds::aliased(constructor->getParent()) ||
          madeLets(constructor))))
      return true;
    if (temporary(*made))
      kept({.kind = Origin::Kind::Temporary}, made->getExprLoc(),
           "its own constructor");
    return true;
  }

  bool VisitCXXConstructExpr(clang::CXXConstructExpr *construct) {
    const clang::CXXConstructorDecl *constructor = construct->getConstructor();
    const llvm::SaveAndRestore<bool> own(inOwn, madeInOwn.contains(construct));
    for (unsigned i = 0;
         constructor != nullptr && i < construct->getNumArgs() &&
         i < constructor->getNumParams();
         ++i)
      argument(*constructor, *constructor->getParamDecl(i),
               *construct->getArg(i), construct->getExprLoc());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  bool safe;
  const RuleReport *report;
  /// RFC 0049: the fix planner, and the member of the object the value
  /// being kept is stored in (D5).
  FixPlanner *fixes;
  /// The function's locals are being marked before its code is made, when the
  /// templates it calls may not have their bodies yet: what they may keep
  /// counts as kept.
  bool early;
  const clang::FieldDecl *keeper = nullptr;
  LocalValues assigned;
  std::set<std::pair<Origin, unsigned>> reported;
  /// Where `keptParameters` keeps what it finds.
  DeclSet<const clang::ParmVarDecl *> *collected = nullptr;
  /// What `keptBy` found in the bodies it read: `done` in full, `read` in
  /// the round that is `running`.
  struct Bodies {
    DeclMap<const clang::FunctionDecl *, DeclSet<const clang::ParmVarDecl *>>
        kept;
    DeclSet<const clang::FunctionDecl *> done;
    DeclSet<const clang::FunctionDecl *> read;
    /// What `returnedBy` found.
    DeclMap<const clang::FunctionDecl *, std::set<Origin>> returned;
    /// What `makes` found.
    DeclMap<const clang::FunctionDecl *,
            std::vector<const clang::CXXConstructorDecl *>>
        made;
    bool running = false;
    bool grew = false;
  };
  std::shared_ptr<Bodies> bodies = std::make_shared<Bodies>();

  /// What the note says of a callee that may keep nothing.
  std::string letting;
  /// Where what is being kept is stored, if that is known.
  const clang::Expr *storedIn = nullptr;
  /// The flow follows what is stored there.
  bool tracked = false;
  /// It is stored in a local container of this function, or a pair and the
  /// like that one is given: it is not kept there (RFC 0048 amendment 24).
  bool inOwn = false;
  /// The function called is a member function, called on `*this`.
  bool onThis = false;
  /// RFC 0053, amendment 171: what is stored is put in the object that this
  /// constructor makes, or in what that one owns.
  bool inMade = false;

  /// `value`, which a member is made from, is an object of the library that
  /// owns what it is given (`std::make_unique<Impl>(&options)`).
  static bool makesPart(const clang::Expr &value) {
    const clang::Expr *made = value.IgnoreUnlessSpelledInSource();
    const auto *record = made->getType()->getAsCXXRecordDecl();
    const auto *call = llvm::dyn_cast<clang::CallExpr>(made);
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    return record != nullptr && isLibrary(*record) &&
           !CxxKinds::shared(record) &&
           (llvm::isa<clang::CXXConstructExpr>(made) ||
            (callee != nullptr && isLibrary(*callee) &&
             !llvm::isa<clang::CXXMethodDecl>(callee)));
  }

  /// `stored` is a member of this object, or of what a `std::unique_ptr` or a
  /// container in it owns.
  static bool partOfThis(const clang::Expr *stored) {
    while (stored != nullptr) {
      stored = stored->IgnoreParenImpCasts();
      if (llvm::isa<clang::CXXThisExpr>(stored))
        return true;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(stored)) {
        stored = member->getBase();
        if (member->isArrow() &&
            !llvm::isa<clang::CXXThisExpr>(stored->IgnoreParenImpCasts()) &&
            !llvm::isa<clang::CXXOperatorCallExpr>(
                stored->IgnoreParenImpCasts()))
          return false;
      } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stored)) {
        stored = partOf(*call);
        // (What a shared pointer names, others may keep. Its operators are
        // members of a base of it.)
        const clang::CXXRecordDecl *owner = stored == nullptr
                                                ? nullptr
                                                : stored->IgnoreParenImpCasts()
                                                      ->getType()
                                                      ->getAsCXXRecordDecl();
        if (owner == nullptr || CxxKinds::shared(owner))
          return false;
      } else {
        return false;
      }
    }
    return false;
  }
  llvm::DenseSet<const clang::CXXConstructExpr *> madeInOwn;
  /// The type that the pointer being kept is stored as.
  clang::QualType storedAs;
  /// RFC 0048 amendment 24: what each local that is no pointer was given, by a
  /// value, an assignment or a call; found when it is first asked for.
  using Given = llvm::DenseMap<const clang::VarDecl *,
                               llvm::SmallVector<const clang::Expr *, 2>>;
  mutable std::optional<Given> givenTo;
  /// Those whose contents are being read.
  mutable llvm::SmallPtrSet<const clang::VarDecl *, 4> reading;
  mutable std::map<std::pair<const clang::VarDecl *, const clang::Type *>,
                   std::set<Origin>>
      contained;

  /// The constructions of the library's classes in `given`, which a local
  /// container holds afterwards.
  void noteFollowed(const clang::Stmt *given) {
    if (given == nullptr || llvm::isa<clang::LambdaExpr>(given))
      return;
    if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(given);
        made != nullptr && isLibrary(*made->getConstructor()) &&
        held(made->getType()))
      madeInOwn.insert(made);
    for (const clang::Stmt *child : given->children())
      noteFollowed(child);
  }

  /// Whether the flow follows what an object of `type` holds, and copies no
  /// callable or shared owner out of sight.
  bool held(clang::QualType type) const {
    CxxKinds kinds(ast);
    return kinds.tracked(type) && !kinds.holdsErased(type) &&
           !kinds.polymorphicHolder(type) &&
           !CxxKinds::shared(type->getAsCXXRecordDecl());
  }

  /// Whether `stored` is, or is an element of, a container of the library that
  /// is a local of this very function.
  bool inOwnLocal(const clang::Expr *stored) const {
    if (collected != nullptr || !safe || !followed(stored))
      return false;
    const clang::VarDecl *holder = holderOf(stored);
    return holder != nullptr && holder->getType()->isRecordType() &&
           !llvm::isa<clang::ParmVarDecl>(holder) &&
           holder->getDeclContext() == &function && held(holder->getType());
  }

  /// The local that `expression`, or what it is a part of, is read from:
  /// `stack.back()`, `it->first`, `frames[i].node`.
  static const clang::VarDecl *holderOf(const clang::Expr *expression) {
    for (unsigned depth = 0; expression != nullptr && depth < 24; ++depth) {
      const clang::Expr *e = expression->IgnoreParenImpCasts();
      if (const auto *made = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
        e = made->getSubExpr()->IgnoreParenImpCasts();
      if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(e))
        e = cleanups->getSubExpr()->IgnoreParenImpCasts();
      if (const auto *copied = llvm::dyn_cast<clang::CXXConstructExpr>(e);
          copied != nullptr && copied->getNumArgs() == 1)
        e = copied->getArg(0)->IgnoreParenImpCasts();
      expression = nullptr;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        expression = member->getBase();
      } else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
        expression = element->getBase();
      } else if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e)) {
        if (op->getOpcode() == clang::UO_Deref ||
            op->getOpcode() == clang::UO_AddrOf)
          expression = op->getSubExpr();
      } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
        const clang::FunctionDecl *callee = call->getDirectCallee();
        if (callee == nullptr || !isLibrary(*callee))
          return nullptr;
        if (const auto *called = llvm::dyn_cast<clang::CXXMemberCallExpr>(call))
          expression = called->getImplicitObjectArgument();
        else if (call->getNumArgs() != 0)
          expression = call->getArg(0);
      } else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        if (const auto *binding =
                llvm::dyn_cast<clang::BindingDecl>(named->getDecl()))
          variable =
              llvm::dyn_cast<clang::VarDecl>(binding->getDecomposedDecl());
        if (variable == nullptr || !variable->hasLocalStorage() ||
            variable->getType()->isPointerType())
          return nullptr;
        if (!variable->getType()->isReferenceType())
          return variable;
        expression = variable->getInit();
      }
    }
    return nullptr;
  }

  /// The body of the function, or of the one that a lambda is written in.
  const clang::Stmt *wholeBody() const {
    const clang::FunctionDecl *outer = &function;
    for (const clang::DeclContext *around = &function; around != nullptr;
         around = around->getParent())
      if (const auto *found = llvm::dyn_cast<clang::FunctionDecl>(around))
        outer = found;
    return outer->getBody();
  }

  static void findGiven(const clang::Stmt *statement, Given &given) {
    if (statement == nullptr)
      return;
    const auto give = [&](const clang::Expr *into, const clang::Expr *value) {
      const clang::VarDecl *holder = holderOf(into);
      if (holder != nullptr && (holder->getType()->isRecordType() ||
                                holder->getType()->isArrayType()))
        given[holder].push_back(value);
    };
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement)) {
      for (const clang::Decl *each : declaration->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
            variable != nullptr && variable->hasInit() &&
            variable->hasLocalStorage() &&
            (variable->getType()->isRecordType() ||
             variable->getType()->isArrayType()))
          given[variable].push_back(variable->getInit());
    } else if (const auto *op =
                   llvm::dyn_cast<clang::BinaryOperator>(statement)) {
      if (op->getOpcode() == clang::BO_Assign)
        give(op->getLHS(), op->getRHS());
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
      // (What a call may change is given the rest of what it takes.)
      const clang::FunctionDecl *callee = call->getDirectCallee();
      const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(callee);
      const bool instance = method != nullptr && method->isInstance();
      const clang::Expr *object = nullptr;
      const unsigned first = objectArguments(*call);
      if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call))
        object = member->getImplicitObjectArgument();
      else if (instance && first != 0)
        object = call->getArg(0);
      const auto giveRest = [&](const clang::Expr *into) {
        for (unsigned i = first; i < call->getNumArgs(); ++i)
          if (call->getArg(i) != into)
            give(into, call->getArg(i));
      };
      if (object != nullptr && (method == nullptr || !method->isConst()))
        giveRest(object);
      for (unsigned i = first; i < call->getNumArgs(); ++i) {
        const clang::ParmVarDecl *parameter =
            callee != nullptr && i - first < callee->getNumParams()
                ? callee->getParamDecl(i - first)
                : nullptr;
        if (parameter != nullptr && parameter->getType()->isReferenceType() &&
            parameter->getType()->getPointeeType().isConstQualified())
          continue;
        giveRest(call->getArg(i));
      }
    }
    for (const clang::Stmt *child : statement->children())
      findGiven(child, given);
  }

  /// Where the pointers of `type` that `holder` was given point.
  std::set<Origin> contents(const clang::VarDecl &holder,
                            clang::QualType type) const {
    const auto key = std::pair(&holder, type.getCanonicalType().getTypePtr());
    if (const auto found = contained.find(key); found != contained.end())
      return found->second;
    std::set<Origin> found;
    if (!reading.insert(&holder).second)
      return found;
    if (!givenTo)
      findGiven(wholeBody(), givenTo.emplace());
    // (`givenTo` does not change any more.)
    if (const auto values = givenTo->find(&holder); values != givenTo->end())
      for (const clang::Expr *value : values->second)
        pointersIn(value, type, found);
    reading.erase(&holder);
    if (reading.empty())
      contained.emplace(key, found);
    return found;
  }

  void pointersIn(const clang::Stmt *statement, clang::QualType type,
                  std::set<Origin> &found) const {
    if (statement == nullptr || llvm::isa<clang::LambdaExpr>(statement))
      return;
    const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
    if (expression != nullptr && expression->getType()->isPointerType()) {
      const clang::QualType pointee = expression->getType()->getPointeeType();
      if (pointee->isVoidType() || type->isVoidPointerType() ||
          CxxKinds::related(pointee, type))
        found.merge(valueOrigins(expression));
      return;
    }
    if (const auto *named =
            llvm::dyn_cast_or_null<clang::DeclRefExpr>(expression)) {
      if (const clang::VarDecl *holder = holderOf(named))
        found.merge(contents(*holder, type));
      return;
    }
    for (const clang::Stmt *child : statement->children())
      pointersIn(child, type, found);
  }

  /// RFC 0052, amendment 22: whether `into` names a variable `closure`
  /// captured by reference, or a part of it, so that the flow follows what
  /// each call stores there.
  static bool capturedByReference(const clang::Expr *into,
                                  const clang::CXXRecordDecl &closure) {
    if (into == nullptr)
      return false;
    into = into->IgnoreParenImpCasts();
    while (const auto *call = llvm::dyn_cast<clang::CallExpr>(into)) {
      const clang::Expr *object = partOf(*call);
      if (object == nullptr)
        return false;
      into = object->IgnoreParenImpCasts();
    }
    while (const auto *access = llvm::dyn_cast<clang::MemberExpr>(into)) {
      if (access->isArrow())
        return false;
      into = access->getBase()->IgnoreParenImpCasts();
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(into);
    return named != nullptr && !named->getType()->isPointerType() &&
           llvm::any_of(closure.captures(),
                        [&](const clang::LambdaCapture &capture) {
                          return capture.capturesVariable() &&
                                 capture.getCaptureKind() == clang::LCK_ByRef &&
                                 capture.getCapturedVar() == named->getDecl();
                        });
  }

  /// Whether `call` is of a function of the standard library (an algorithm)
  /// that runs a callable of class `closure` it is given before it returns,
  /// and keeps it in nothing it returns, or nothing that is used: `alone`, the
  /// call is a statement. (`std::ranges::for_each` is an object.)
  static bool runsNow(const clang::CallExpr &call,
                      const clang::CXXRecordDecl &closure, bool alone) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const auto *operation = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&call);
    const bool object =
        operation != nullptr && operation->getOperator() == clang::OO_Call &&
        operation->getArg(0)->getType()->getAsCXXRecordDecl() != nullptr &&
        operation->getArg(0)->getType()->getAsCXXRecordDecl()->isEmpty();
    if (callee == nullptr || !isStandard(*callee) ||
        (llvm::isa<clang::CXXMethodDecl>(callee) && !object) ||
        core::LibrarySpec::shipped().functionIs(
            CxxKinds::qualifiedName(*callee), "spawns"))
      return false;
    const auto holds = [&](clang::QualType type, unsigned depth,
                           const auto &self) -> bool {
      const clang::CXXRecordDecl *record =
          type.getNonReferenceType()->getAsCXXRecordDecl();
      if (record == nullptr)
        return false;
      if (record == &closure)
        return true;
      const auto *made =
          llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record);
      return made != nullptr &&
             (depth > 6 || llvm::any_of(CxxKinds::typeArguments(*made),
                                        [&](clang::QualType argument) {
                                          return self(argument, depth + 1,
                                                      self);
                                        }));
    };
    // (The callable itself is one more use of it.)
    return alone || call.getType()->getAsCXXRecordDecl() == &closure ||
           !holds(call.getType(), 0, holds);
  }

  /// RFC 0052, amendment 22: `parameter` is of a lambda that the function
  /// only calls, whose calls, each in sight, take what the lambda keeps.
  bool calledOnly(const clang::ParmVarDecl &parameter) const {
    const auto *call =
        llvm::dyn_cast<clang::CXXMethodDecl>(parameter.getDeclContext());
    if (call == nullptr || !call->getParent()->isLambda() ||
        call->getOverloadedOperator() != clang::OO_Call ||
        !capturedByReference(storedIn, *call->getParent()))
      return false;
    const clang::CXXRecordDecl *closure = call->getParent();
    unsigned uses = 0;
    unsigned calls = 0;
    const auto named = [&](const clang::Expr *expression) {
      const clang::QualType type = expression->getType();
      return type->getAsCXXRecordDecl() == closure &&
             llvm::isa<clang::DeclRefExpr, clang::LambdaExpr>(expression);
    };
    // (`std::for_each` returns the callable: one more, if it is used.)
    const auto returned = [&](const clang::Expr *expression) {
      return llvm::isa<clang::CallExpr>(expression) &&
             expression->getType()->getAsCXXRecordDecl() == closure;
    };
    llvm::SmallPtrSet<const clang::Stmt *, 8> alone;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr)
        return;
      if (const auto *expression = llvm::dyn_cast<clang::Expr>(statement);
          expression != nullptr && (named(expression) || returned(expression)))
        ++uses;
      if (llvm::isa<clang::CompoundStmt>(statement))
        for (const clang::Stmt *child : statement->children())
          if (const auto *expression =
                  llvm::dyn_cast_or_null<clang::Expr>(child)) {
            alone.insert(expression->IgnoreImplicit());
            if (returned(expression->IgnoreImplicit()))
              ++calls;
          }
      const auto itself = [&](const clang::Stmt *stated) {
        const auto *invoked =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(stated);
        if (invoked == nullptr || invoked->getOperator() != clang::OO_Call)
          return false;
        const clang::Expr *object = invoked->getArg(0)->IgnoreParenImpCasts();
        if (const auto *made =
                llvm::dyn_cast<clang::MaterializeTemporaryExpr>(object))
          object = made->getSubExpr()->IgnoreParenImpCasts();
        return named(object);
      };
      if (itself(statement)) {
        ++calls;
      } else if (const auto *given = llvm::dyn_cast<clang::CallExpr>(statement);
                 given != nullptr &&
                 runsNow(*given, *closure, alone.contains(given))) {
        for (const clang::Expr *argument : given->arguments()) {
          argument = argument->IgnoreParenImpCasts();
          if (const auto *made =
                  llvm::dyn_cast<clang::MaterializeTemporaryExpr>(argument))
            argument = made->getSubExpr()->IgnoreParenImpCasts();
          if (const auto *copy =
                  llvm::dyn_cast<clang::CXXConstructExpr>(argument);
              copy != nullptr && copy->getNumArgs() == 1)
            argument = copy->getArg(0)->IgnoreParenImpCasts();
          if (named(argument))
            ++calls;
        }
      }
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement))
        for (const clang::Decl *each : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
              variable != nullptr && variable->getInit() != nullptr &&
              !variable->getType()->isReferenceType() &&
              named(variable->getInit()->IgnoreImplicit()))
            ++calls;
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(function.getBody(), visit);
    return uses != 0 && uses == calls;
  }

  /// The parameters (null for `this`) whose addresses `definition` keeps, read
  /// from its body
  /// and those of the functions it calls: again, for ones that call each
  /// other, until nothing more is found.
  const DeclSet<const clang::ParmVarDecl *> &
  keptBy(const clang::FunctionDecl &definition) {
    DeclSet<const clang::ParmVarDecl *> &found = bodies->kept[&definition];
    if (bodies->done.contains(&definition) ||
        !bodies->read.insert(&definition).second)
      return found;
    const bool first = !std::exchange(bodies->running, true);
    do {
      if (first) {
        bodies->read = {&definition};
        bodies->grew = false;
      }
      Kept within(ast, definition, safe, nullptr, nullptr);
      within.bodies = bodies;
      within.early = early;
      const std::size_t before = found.size();
      found.merge(within.keptParameters());
      bodies->grew |= found.size() != before;
    } while (first && bodies->grew);
    if (first) {
      bodies->done.merge(bodies->read);
      bodies->read.clear();
      bodies->running = false;
    }
    return found;
  }

  /// Whether the body of `callee` is in sight, which says what it keeps.
  static bool seen(const clang::FunctionDecl &callee) {
    const clang::FunctionDecl *definition = nullptr;
    return callee.hasBody(definition) && !definition->isDependentContext();
  }

  /// `callee`, a function of the program whose body is in sight, keeps the
  /// address of what `parameter` refers to without saying so: a lambda, or a
  /// template whose parameter may be anything.
  bool bodyKeeps(const clang::FunctionDecl &callee,
                 const clang::ParmVarDecl &parameter) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    const bool lambda = method != nullptr && method->getParent()->isLambda();
    if (!parameter.getType()->isReferenceType() &&
        !parameter.getType()->isPointerType())
      return false;
    if (isLibrary(callee) || (!lambda && !generic(parameter)))
      return false;
    const clang::FunctionDecl *definition = nullptr;
    if (!callee.hasBody(definition) || definition->isDependentContext())
      return false;
    const unsigned index = parameter.getFunctionScopeIndex();
    return index < definition->getNumParams() &&
           keptBy(*definition).contains(definition->getParamDecl(index));
  }

  /// RFC 0053, amendment 92: the constructors of the program's classes that a
  /// template of the library runs, itself or by what it calls of the library's:
  /// `std::make_shared<Task>(pool)`, `tasks.emplace_back(pool)`.
  const std::vector<const clang::CXXConstructorDecl *> &
  makes(const clang::FunctionDecl &callee) {
    const auto [found, inserted] = bodies->made.try_emplace(&callee);
    if (!inserted)
      return found->second;
    std::vector<const clang::CXXConstructorDecl *> made;
    if (early) {
      const auto add = [&](clang::QualType type, unsigned depth,
                           const auto &self) -> void {
        const clang::CXXRecordDecl *record =
            type.getNonReferenceType()->getAsCXXRecordDecl();
        if (record == nullptr || !record->hasDefinition() || depth > 6)
          return;
        if (!isLibrary(*record)) {
          // (Declaration iterators give values, which libc++'s `insert` does
          // not take.)
          for (const clang::CXXConstructorDecl *each :
               record->getDefinition()->ctors())
            made.push_back(each);
        } else if (const auto *of =
                       llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
                           record)) {
          for (const clang::QualType argument : CxxKinds::typeArguments(*of))
            self(argument, depth + 1, self);
        }
      };
      add(callee.getReturnType(), 0, add);
      if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee))
        add(ast.getCanonicalTagType(method->getParent()), 0, add);
      if (const auto *arguments = callee.getTemplateSpecializationArgs())
        for (const clang::TemplateArgument &argument : arguments->asArray())
          if (argument.getKind() == clang::TemplateArgument::Type)
            add(argument.getAsType(), 0, add);
      return bodies->made[&callee] = std::move(made);
    }
    llvm::SmallPtrSet<const clang::FunctionDecl *, 32> seen;
    llvm::SmallVector<const clang::FunctionDecl *, 32> all{&callee};
    const auto runs = [&](const clang::FunctionDecl *each) {
      if (each != nullptr && isLibrary(*each))
        all.push_back(each);
    };
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr)
        return;
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
        runs(call->getDirectCallee());
      } else if (const auto *inherited =
                     llvm::dyn_cast<clang::CXXInheritedCtorInitExpr>(
                         statement)) {
        runs(inherited->getConstructor());
      } else if (const auto *construct =
                     llvm::dyn_cast<clang::CXXConstructExpr>(statement)) {
        const clang::CXXConstructorDecl *constructor =
            construct->getConstructor();
        runs(constructor);
        if (!isLibrary(*constructor) && !constructor->getParent()->isLambda() &&
            constructor->getNumParams() != 0 &&
            !constructor->isCopyOrMoveConstructor() &&
            !llvm::is_contained(made, constructor))
          made.push_back(constructor);
      }
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    while (!all.empty() && seen.size() < 512) {
      const clang::FunctionDecl *definition = nullptr;
      if (!all.pop_back_val()->hasBody(definition) ||
          definition->isDependentContext() || !seen.insert(definition).second)
        continue;
      if (const auto *constructor =
              llvm::dyn_cast<clang::CXXConstructorDecl>(definition))
        for (const clang::CXXCtorInitializer *each : constructor->inits())
          visit(initial(*each), visit);
      visit(definition->getBody(), visit);
    }
    return bodies->made[&callee] = std::move(made);
  }

  /// `callee`, a template of the library, gives an argument of type `given` to
  /// a constructor of the program that keeps its address.
  bool madeKeeps(const clang::FunctionDecl &callee,
                 const clang::ParmVarDecl &parameter, clang::QualType given) {
    if (!isLibrary(callee) || !parameter.getType()->isReferenceType() ||
        callee.getPrimaryTemplate() == nullptr)
      return false;
    const bool pointer = given->isPointerType();
    const auto takes = [&](const clang::ParmVarDecl *each) {
      const clang::QualType type = each->getType();
      return (pointer ? type->isPointerType() : type->isReferenceType()) &&
             CxxKinds::related(pointer ? given->getPointeeType() : given,
                               type->getPointeeType());
    };
    // (Copied: a body that is read finds more.)
    const std::vector<const clang::CXXConstructorDecl *> made = makes(callee);
    return llvm::any_of(made, [&](const clang::CXXConstructorDecl *each) {
      return llvm::any_of(
          each->parameters(), [&](const clang::ParmVarDecl *to) {
            return takes(to) &&
                   ((keeps(to->getType()) && !bodyLets(*each, *to)) ||
                    bodyKeeps(*each, *to));
          });
    });
  }

  /// §4: a view's member (a `WEAVEC_BORROWED` pointer) holds a borrow the
  /// rules follow (X3, X4); storing in it keeps nothing.
  bool borrowed(const clang::ValueDecl *member) const {
    return member != nullptr &&
           hasAnnotation(annotationsOf(member->getType(), ast),
                         BorrowedAnnotation);
  }

  std::string spelled(const clang::Expr *expression) const {
    const llvm::StringRef text = clang::Lexer::getSourceText(
        clang::CharSourceRange::getTokenRange(expression->getSourceRange()),
        ast.getSourceManager(), ast.getLangOpts());
    return text.empty() || text.size() > 40 ? std::string("memory")
                                            : text.str();
  }

  /// RFC 0047 §5, RFC 0048 §4: a class whose objects other objects keep
  /// pointers to: aliased, or of a constructor that keeps its object; or that
  /// callables in its own members may (RFC 0053, amendment 83).
  bool keptType(clang::QualType type, unsigned depth) const {
    while (const clang::ArrayType *array = ast.getAsArrayType(type))
      type = array->getElementType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || depth > 8 || !record->hasDefinition())
      return false;
    record = record->getDefinition();
    CxxKinds of(ast);
    if (CxxKinds::aliased(record) || of.linksItself(*record) ||
        (!isLibrary(*record) && !of.ownCallables(*record).empty()) ||
        (!isLibrary(*record) &&
         llvm::any_of(record->ctors(),
                      [&](const auto *each) { return keepsMade(each); })))
      return true;
    return llvm::any_of(record->fields(),
                        [&](const clang::FieldDecl *field) {
                          return !field->getType()->isReferenceType() &&
                                 keptType(field->getType(), depth + 1);
                        }) ||
           llvm::any_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return keptType(base.getType(), depth + 1);
                        });
  }

  /// A template's parameter whose type is the template's own (`T t`, given
  /// a pointer by an instantiation): a value the template may keep, as a
  /// container keeps its elements.
  static bool generic(const clang::ParmVarDecl &parameter) {
    const auto *owner =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    // (A library template's iterators and pointers are its algorithms'.)
    if (owner == nullptr || isLibrary(*owner))
      return false;
    const clang::FunctionDecl *pattern =
        owner->getTemplateInstantiationPattern();
    if (pattern == nullptr || pattern->getNumParams() == 0)
      return false;
    // (One of `Args ...args` is declared as all of them are.)
    clang::QualType written =
        pattern
            ->getParamDecl(std::min(parameter.getFunctionScopeIndex(),
                                    pattern->getNumParams() - 1))
            ->getType();
    if (const auto *pack = written->getAs<clang::PackExpansionType>())
      written = pack->getPattern();
    written = written.getNonReferenceType();
    return written->isDependentType() && !written->isPointerType();
  }

  /// Whether a parameter keeps what it is given: WEAVEC_ESCAPES, or a
  /// pointer or reference to an aliased class.
  /// (Not one that says WEAVEC_BORROWED: amendment 116.)
  bool keeps(clang::QualType type) const {
    const auto says = annotationsOf(type, ast);
    return hasAnnotation(says, EscapesAnnotation) ||
           (!hasAnnotation(says, BorrowedAnnotation) &&
            CxxKinds::aliased(
                type->getPointeeType().isNull()
                    ? nullptr
                    : type->getPointeeType()->getAsCXXRecordDecl()));
  }
  /// Amendment 116: a constructor of an aliased class whose body, which the
  /// unit has, keeps the address of its object nowhere, nor do those that it
  /// runs for the bases and the members.
  bool madeLets(const clang::CXXConstructorDecl *constructor,
                unsigned depth = 0) {
    if (constructor == nullptr || isLibrary(*constructor))
      return true;
    const clang::FunctionDecl *definition = nullptr;
    if (depth > 8 || keepsMade(constructor) ||
        !constructor->hasBody(definition) || definition->isDependentContext())
      return false;
    return !keptBy(*definition).contains(nullptr) &&
           llvm::all_of(
               llvm::cast<clang::CXXConstructorDecl>(definition)->inits(),
               [&](const clang::CXXCtorInitializer *each) {
                 return madeLets(constructed(initial(*each)), depth + 1);
               });
  }
  /// Amendment 116: the body of `callee`, a function of the program that may be
  /// called by its name alone, keeps no address of what `parameter` refers to,
  /// though its class is aliased.
  bool bodyLets(const clang::FunctionDecl &callee,
                const clang::ParmVarDecl &parameter) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    const clang::FunctionDecl *definition = nullptr;
    const unsigned index = parameter.getFunctionScopeIndex();
    // (A copy or a move that the compiler writes, before it wrote it.)
    if (method != nullptr && method->isDefaulted() &&
        !method->isUserProvided() && copiesPlainly(method->getParent()))
      return true;
    return !hasAnnotation(annotationsOf(parameter.getType(), ast),
                          EscapesAnnotation) &&
           !isLibrary(callee) && (method == nullptr || !method->isVirtual()) &&
           callee.hasBody(definition) && !definition->isDependentContext() &&
           !definition->hasAttr<clang::AnnotateAttr>() &&
           index < definition->getNumParams() &&
           !keptBy(*definition).contains(definition->getParamDecl(index));
  }

  /// RFC 0053 amendment 130: the same of the object that `method` is called on
  /// (`int id() const { return id_; }`).
  bool bodyLetsObject(const clang::CXXMethodDecl &method) {
    const clang::FunctionDecl *definition = nullptr;
    return !hasAnnotation(annotationsOf(method.getType(), ast),
                          EscapesAnnotation) &&
           !isLibrary(method) && !method.isVirtual() &&
           method.hasBody(definition) && !definition->isDependentContext() &&
           !definition->hasAttr<clang::AnnotateAttr>() &&
           !keptBy(*definition).contains(nullptr);
  }

  /// The program wrote no copy or move of `record`, or of its bases and
  /// members, which could keep the address of what is copied.
  static bool copiesPlainly(const clang::CXXRecordDecl *record,
                            unsigned depth = 0) {
    if (record != nullptr)
      record = record->getDefinition();
    if (record == nullptr || isLibrary(*record))
      return true;
    const auto written = [](const clang::CXXMethodDecl *method) {
      const auto *made = llvm::dyn_cast<clang::CXXConstructorDecl>(method);
      return method->isUserProvided() &&
             (method->isCopyAssignmentOperator() ||
              method->isMoveAssignmentOperator() ||
              (made != nullptr && made->isCopyOrMoveConstructor()));
    };
    return depth <= 8 && llvm::none_of(record->methods(), written) &&
           llvm::all_of(record->bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return copiesPlainly(
                              base.getType()->getAsCXXRecordDecl(), depth + 1);
                        }) &&
           llvm::all_of(record->fields(), [&](const clang::FieldDecl *field) {
             return copiesPlainly(field->getType()
                                      ->getBaseElementTypeUnsafe()
                                      ->getAsCXXRecordDecl(),
                                  depth + 1);
           });
  }

  /// The constructor an initialization runs, if it runs one.
  static const clang::CXXConstructorDecl *
  constructed(const clang::Expr *initialization) {
    if (initialization == nullptr)
      return nullptr;
    const clang::Expr *made = initialization->IgnoreImplicit();
    // (`T(x)`, which constructs as `T t(x)` does.)
    if (const auto *cast = llvm::dyn_cast<clang::CXXFunctionalCastExpr>(made))
      made = cast->getSubExpr()->IgnoreImplicit();
    const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(made);
    return construct == nullptr ? nullptr : construct->getConstructor();
  }

  /// What an initializer runs: a member's default initializer, if it is it.
  static const clang::Expr *initial(const clang::CXXCtorInitializer &each) {
    const auto *byDefault =
        llvm::dyn_cast<clang::CXXDefaultInitExpr>(each.getInit());
    return byDefault != nullptr ? byDefault->getExpr() : each.getInit();
  }

  /// Whether a temporary is no local (one a local reference extends too).
  static bool temporary(const clang::MaterializeTemporaryExpr &made) {
    const auto *extended =
        llvm::dyn_cast_or_null<clang::VarDecl>(made.getExtendingDecl());
    return extended == nullptr || extended->hasLocalStorage();
  }

  /// Whether a constructor keeps the object it makes: it says
  /// WEAVEC_ESCAPES, or its definition here makes a member or base that is
  /// kept, or is implicit and points a member into the object (a safe
  /// written one that does not say so is an error where it is made).
  bool keepsMade(const clang::CXXConstructorDecl *constructor,
                 unsigned depth = 0) const {
    const clang::FunctionDecl *definition = nullptr;
    if (constructor == nullptr || depth > 8)
      return false;
    if (hasAnnotation(annotationsOf(constructor->getType(), ast),
                      EscapesAnnotation))
      return true;
    return constructor->isDefined(definition) &&
           llvm::any_of(
               llvm::cast<clang::CXXConstructorDecl>(definition)->inits(),
               [&](const clang::CXXCtorInitializer *each) {
                 const clang::FieldDecl *member = each->getAnyMember();
                 return keepsMade(constructed(initial(*each)), depth + 1) ||
                        (definition->isImplicit() && member != nullptr &&
                         member->getType()->isPointerType() &&
                         !borrowed(member) &&
                         valueOrigins(initial(*each))
                             .contains({.kind = Origin::Kind::This}));
               });
  }

  /// Whether a member function keeps its object: WEAVEC_ESCAPES after its
  /// parameter list, or an aliased class's.
  bool keepsThis(const clang::CXXMethodDecl &method) const {
    return (CxxKinds::aliased(method.getParent()) &&
            !CxxKinds::lendsObject(method)) ||
           hasAnnotation(annotationsOf(method.getType(), ast),
                         EscapesAnnotation);
  }

  /// RFC 0048 amendment 26: a member function of a container that looks for
  /// the pointer it is given: one that has a `const` twin (`find`,
  /// `lower_bound`), or that returns a count (`erase`, `count`).
  bool onlySearches(const clang::CXXMethodDecl &method) const {
    if (!CxxKinds::libraryOwner(method.getParent()) || !method.getIdentifier())
      return false;
    const clang::QualType result = method.getReturnType();
    CxxKinds kinds(ast);
    return method.isConst() || kinds.accessor(method) ||
           (result->isIntegerType() && !result->isBooleanType());
  }

  /// What a library container of pointers keeps of a pointer argument: not a
  /// pointer to the elements (an iterator), nor what a view points to (a
  /// `std::span`), whose borrow the flow follows.
  bool storesPointers(const clang::FunctionDecl &callee,
                      clang::QualType given) const {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    const auto *specialization =
        method == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
                  method->getParent());
    if (specialization == nullptr || !isLibrary(*specialization) ||
        CxxKinds::pointerClass(
            callee.getASTContext().getCanonicalTagType(specialization)) ||
        onlySearches(*method))
      return false;
    const auto elements = [&](clang::QualType kept) {
      return !kept->isVoidPointerType() &&
             clang::ASTContext::hasSameUnqualifiedType(kept,
                                                       given->getPointeeType());
    };
    bool stores = false;
    for (const clang::TemplateArgument &argument :
         specialization->getTemplateArgs().asArray())
      if (argument.getKind() == clang::TemplateArgument::Type &&
          argument.getAsType()->isPointerType()) {
        if (elements(argument.getAsType()))
          return false;
        stores = !argument.getAsType()->isFunctionPointerType() || stores;
      }
    return stores;
  }

  /// `callee`, a template of the library, moves the object it is given
  /// (`std::make_unique<Node>(Node())`), and the program wrote no move for its
  /// class; nor does a constructor that is given it keep it.
  bool movesOn(const clang::FunctionDecl &callee,
               const clang::ParmVarDecl &parameter, clang::QualType given) {
    return isLibrary(callee) && callee.getPrimaryTemplate() != nullptr &&
           parameter.getType()->isRValueReferenceType() &&
           copiesPlainly(given.getNonReferenceType()->getAsCXXRecordDecl()) &&
           !madeKeeps(callee, parameter, given);
  }

  /// `callee`, of a container of the library, a `std::optional` or a
  /// `std::pair`, copies or moves the element it is given (`push_back`), and
  /// the program wrote neither for its class.
  static bool storesCopy(const clang::FunctionDecl &callee,
                         const clang::ParmVarDecl &parameter) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    const auto *of =
        method == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
                  method->getParent());
    const clang::QualType element = parameter.getType().getNonReferenceType();
    return of != nullptr && isLibrary(*of) &&
           // (A `std::pair`, not a `std::reference_wrapper`.)
           (CxxKinds::libraryOwner(of) ||
            llvm::none_of(of->fields(),
                          [](const clang::FieldDecl *field) {
                            return CxxKinds::pointerLike(field->getType());
                          })) &&
           copiesPlainly(element->getAsCXXRecordDecl()) &&
           llvm::any_of(CxxKinds::typeArguments(*of),
                        [&](clang::QualType argument) {
                          return clang::ASTContext::hasSameUnqualifiedType(
                              argument, element);
                        });
  }

  /// RFC 0053, amendment 257: a template of the program (`D &attach(A
  /// &&...args)`) says that it keeps what it is given, and hands `parameter`,
  /// in the body made for this call, only to templates of the library that make
  /// an object whose constructor takes it by value: a number, or a value of the
  /// parameter's own type (what that borrows, the flow follows).
  bool handsByValue(const clang::FunctionDecl &callee,
                    const clang::ParmVarDecl &parameter) {
    const clang::FunctionDecl *definition = nullptr;
    const clang::QualType given =
        parameter.getType().getNonReferenceType().getUnqualifiedType();
    if (isLibrary(callee) || !parameter.getType()->isReferenceType() ||
        !callee.hasBody(definition) || !definition->isTemplateInstantiation() ||
        definition->isDependentContext())
      return false;
    const auto *own =
        definition->getParamDecl(parameter.getFunctionScopeIndex());
    const auto takes = [&](const clang::CallExpr &call, unsigned index) {
      const clang::FunctionDecl *to = call.getDirectCallee();
      if (to == nullptr || !isLibrary(*to) ||
          llvm::isa<clang::CXXOperatorCallExpr>(call) ||
          to->getPrimaryTemplate() == nullptr)
        return false;
      const std::vector<const clang::CXXConstructorDecl *> &made = makes(*to);
      if (made.size() != 1 || made.front()->getNumParams() != call.getNumArgs())
        return false;
      const clang::QualType type =
          made.front()->getParamDecl(index)->getType().getUnqualifiedType();
      return (type->isArithmeticType() && given->isArithmeticType()) ||
             clang::ASTContext::hasSameType(type, given) ||
             // (A `std::function` holds a copy of the lambda.)
             (CxxKinds::anyLambda(given) && !type->isReferenceType() &&
              CxxKinds::anyCallable(type) && CxxKinds(ast).erased(type));
    };
    // Every use of it is `std::forward<A>(args)`, an argument of such a call.
    bool lets = true;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr || !lets)
        return;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          named != nullptr && named->getDecl() == own) {
        lets = false;
        return;
      }
      const auto *call = llvm::dyn_cast<clang::CallExpr>(statement);
      for (const clang::Stmt *child : statement->children()) {
        const auto *forwards = llvm::dyn_cast_or_null<clang::CallExpr>(child);
        const auto *named =
            forwards == nullptr || forwards->getNumArgs() != 1 ||
                    !namesArgument(forwards->getBuiltinCallee())
                ? nullptr
                : llvm::dyn_cast<clang::DeclRefExpr>(
                      forwards->getArg(0)->IgnoreParenImpCasts());
        if (named != nullptr && named->getDecl() == own && call != nullptr) {
          const auto at = llvm::find(call->arguments(), forwards);
          if (at != call->arguments().end() &&
              takes(*call, static_cast<unsigned>(
                               std::distance(call->arguments().begin(), at))))
            continue;
        }
        self(child, self);
      }
    };
    visit(definition->getBody(), visit);
    return lets;
  }

  /// What to write if `callee`, a function of the program that another file
  /// has the body of, keeps nothing of what it is given: only its class says
  /// that it may.
  static std::string lettingHint(const clang::FunctionDecl &callee,
                                 const std::string &what,
                                 const std::string &where) {
    const clang::FunctionDecl *definition = nullptr;
    if (isLibrary(callee) || callee.hasBody(definition))
      return {};
    return "if '" + callee.getNameAsString() + "' keeps no address of " + what +
           ", write WEAVEC_BORROWED after " + where + " instead";
  }

  /// `std::move` and the library's other functions that return the object they
  /// are given.
  [[nodiscard]] static bool namesArgument(unsigned builtin) {
    switch (builtin) {
    case clang::Builtin::BImove:
    case clang::Builtin::BImove_if_noexcept:
    case clang::Builtin::BIforward:
    case clang::Builtin::BIforward_like:
    case clang::Builtin::BIas_const:
      return true;
    default:
      return false;
    }
  }

  /// `*this`, as the object of a call.
  static bool isThis(const clang::Expr *object) {
    object = object->IgnoreParenImpCasts();
    if (const auto *read = llvm::dyn_cast<clang::UnaryOperator>(object);
        read != nullptr && read->getOpcode() == clang::UO_Deref)
      object = read->getSubExpr()->IgnoreParenImpCasts();
    return llvm::isa<clang::CXXThisExpr>(object);
  }

  /// RFC 0053, amendment 234: `callee`, whose body is in sight, says that it
  /// keeps `parameter`, and keeps only what that owns, in its object:
  /// `where_[id] = std::prev(level.end())`.
  bool keepsNoAddress(const clang::FunctionDecl &callee,
                      const clang::ParmVarDecl &parameter) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    const clang::FunctionDecl *definition = nullptr;
    const unsigned index = parameter.getFunctionScopeIndex();
    return method != nullptr && !method->isVirtual() && !isLibrary(callee) &&
           callee.hasBody(definition) && !definition->isDependentContext() &&
           index < definition->getNumParams() &&
           !keptBy(*definition).contains(definition->getParamDecl(index));
  }

  void argument(const clang::FunctionDecl &callee,
                const clang::ParmVarDecl &parameter,
                const clang::Expr &argument, clang::SourceLocation at) {
    // (`std::move(x)` is a cast: what it is given to may keep it.)
    if (namesArgument(callee.getBuiltinID()))
      return;
    const clang::QualType type = parameter.getType();
    const std::string what = "'" + callee.getNameAsString() + "'";
    const clang::QualType given = argument.IgnoreParenImpCasts()->getType();
    const bool held = isLibrary(callee) && given->isPointerType() &&
                      storesPointers(callee, given);
    if (keeps(type) &&
        (bodyLets(callee, parameter) || storesCopy(callee, parameter) ||
         movesOn(callee, parameter, given)))
      return;
    if (keeps(type) && handsByValue(callee, parameter)) {
      // (Of a pointer, what it points to is kept.)
      if (given->isPointerType())
        keep(valueOrigins(&argument), at, what);
      return;
    }
    // Amendment 25: the table says that the object keeps it. (One that a
    // constructor is given through a parameter of this function goes where the
    // object does.)
    const bool made = llvm::isa<clang::CXXConstructorDecl>(callee);
    if (standardKeeps(callee) &&
        (type->isPointerType() || type->isLValueReferenceType()) &&
        !type->isFunctionPointerType() &&
        !type->getPointeeType().isConstQualified()) {
      std::set<Origin> origins = type->isPointerType()
                                     ? valueOrigins(&argument)
                                     : objectOrigins(&argument);
      if (made)
        std::erase_if(origins, [](const Origin &origin) {
          return origin.kind != Origin::Kind::Local;
        });
      keep(origins, at, what);
      return;
    }
    const llvm::SaveAndRestore<std::string> unless(
        letting,
        keeps(type) &&
                !hasAnnotation(annotationsOf(type, ast), EscapesAnnotation)
            ? lettingHint(callee,
                          "what '" + parameter.getNameAsString() +
                              "' refers to",
                          type->isPointerType() ? "that parameter's '*'"
                                                : "that parameter's "
                                                  "'&'")
            : "");
    // (The constructor of an element says what it does with the pointer.)
    const llvm::SaveAndRestore<bool> own(
        inOwn, inOwn && !keeps(type) && !madeKeeps(callee, parameter, given));
    if (type->isReferenceType() && keeps(type)) {
      std::set<Origin> origins = objectOrigins(&argument);
      if (onThis && keepsNoAddress(callee, parameter))
        std::erase_if(origins, [](const Origin &origin) {
          return origin.kind == Origin::Kind::This;
        });
      keep(origins, at, what);
    } else if ((type->isPointerType() &&
                (keeps(type) || (generic(parameter) && !seen(callee)))) ||
               held) {
      // (The flow follows what a constructed container holds too.)
      const llvm::SaveAndRestore<bool> follows(
          tracked, held && (followed(storedIn) ||
                            llvm::isa<clang::CXXConstructorDecl>(callee)));
      const llvm::SaveAndRestore<clang::QualType> as(
          storedAs, held ? given : clang::QualType());
      keep(valueOrigins(&argument), at, what);
    } else if (bodyKeeps(callee, parameter)) {
      keep(type->isPointerType() ? valueOrigins(&argument)
                                 : objectOrigins(&argument),
           at, what);
    } else if (madeKeeps(callee, parameter, given)) {
      keep(given->isPointerType() ? valueOrigins(&argument)
                                  : objectOrigins(&argument),
           at, what);
    }
  }

  /// Where a pointer value points: into a local, a parameter's referent,
  /// `this`; nothing for a pointer loaded from memory or returned.
  std::set<Origin> valueOrigins(const clang::Expr *expression,
                                unsigned depth = 0) const {
    std::set<Origin> found;
    // (A function lives as long as the program.)
    if (expression == nullptr || depth > 12 ||
        expression->getType()->isFunctionPointerType())
      return found;
    const clang::Expr *e = expression->IgnoreParenCasts();
    if (const auto *made = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
      e = made->getSubExpr()->IgnoreParenCasts();
    if (const auto *cleanups = llvm::dyn_cast<clang::ExprWithCleanups>(e))
      e = cleanups->getSubExpr()->IgnoreParenCasts();
    if (e->getType()->isArrayType()) {
      found = objectOrigins(e, depth + 1);
    } else if (llvm::isa<clang::CXXThisExpr>(e)) {
      found.insert({.kind = Origin::Kind::This});
    } else if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
               op != nullptr && op->getOpcode() == clang::UO_AddrOf) {
      found = objectOrigins(op->getSubExpr(), depth + 1);
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
               call != nullptr && call->getNumArgs() == 1 &&
               (call->getBuiltinCallee() == clang::Builtin::BIaddressof ||
                call->getBuiltinCallee() == clang::Builtin::BI__addressof ||
                call->getBuiltinCallee() ==
                    clang::Builtin::BI__builtin_addressof)) {
      found = objectOrigins(call->getArg(0), depth + 1);
    } else if (const auto *same = llvm::dyn_cast<clang::CallExpr>(e);
               same != nullptr && same->getNumArgs() == 1 &&
               namesArgument(same->getBuiltinCallee())) {
      found = valueOrigins(same->getArg(0), depth + 1);
    } else if (const auto *result = llvm::dyn_cast<clang::CallExpr>(e)) {
      found = callOrigins(*result, e->getType()->getPointeeType(), depth + 1);
      if (const clang::VarDecl *holder = holderOf(e))
        found.merge(contents(*holder, e->getType()));
    } else if (llvm::isa<clang::MemberExpr, clang::ArraySubscriptExpr>(e) ||
               (llvm::isa<clang::DeclRefExpr>(e) &&
                localPointer(e) == nullptr)) {
      if (const clang::VarDecl *holder = holderOf(e))
        found = contents(*holder, e->getType());
    } else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      if (const auto *parameter =
              llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
          parameter != nullptr && parameter->getType()->isPointerType()) {
        found.insert({.kind = Origin::Kind::Parameter, .variable = parameter});
      } else if (const clang::VarDecl *variable = localPointer(named)) {
        const auto values = assigned.find(variable);
        if (values != assigned.end())
          for (const clang::Expr *value : values->second)
            found.merge(valueOrigins(value, depth + 1));
      }
    } else if (const auto *conditional =
                   llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      found = valueOrigins(conditional->getTrueExpr(), depth + 1);
      found.merge(valueOrigins(conditional->getFalseExpr(), depth + 1));
    } else if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (binary->getOpcode() == clang::BO_Comma)
        found = valueOrigins(binary->getRHS(), depth + 1);
      else if (binary->isAdditiveOp())
        found = valueOrigins(binary->getLHS()->getType()->isPointerType()
                                 ? binary->getLHS()
                                 : binary->getRHS(),
                             depth + 1);
    }
    return found;
  }

  /// What an lvalue is a part of.
  std::set<Origin> objectOrigins(const clang::Expr *expression,
                                 unsigned depth = 0) const {
    std::set<Origin> found;
    if (expression == nullptr || depth > 12)
      return found;
    // (IgnoreParenImpCasts would look through a temporary too.)
    const clang::Expr *e = expression->IgnoreParens();
    while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e))
      e = cast->getSubExpr()->IgnoreParens();
    if (const auto *made = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e)) {
      if (temporary(*made))
        found.insert({.kind = Origin::Kind::Temporary});
      return found;
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      // (`const auto &[low, high] = pair;`: a part of what it was made from.)
      if (const auto *part =
              llvm::dyn_cast<clang::BindingDecl>(named->getDecl()))
        return objectOrigins(part->getHoldingVar() != nullptr
                                 ? part->getHoldingVar()->getInit()
                                 : part->getBinding(),
                             depth + 1);
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (variable == nullptr)
        return found;
      if (variable->getType()->isReferenceType()) {
        if (llvm::isa<clang::ParmVarDecl>(variable))
          found.insert({.kind = Origin::Kind::Parameter, .variable = variable});
        else if (variable->hasLocalStorage() && variable->hasInit())
          found = objectOrigins(variable->getInit(), depth + 1);
      } else if (variable->hasLocalStorage() ||
                 variable->getTLSKind() != clang::VarDecl::TLS_None) {
        found.insert({.kind = Origin::Kind::Local, .variable = variable});
      }
      return found;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (member->getMemberDecl()->getType()->isReferenceType())
        return found;
      return member->isArrow() ? valueOrigins(member->getBase(), depth + 1)
                               : objectOrigins(member->getBase(), depth + 1);
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && op->getOpcode() == clang::UO_Deref)
      return valueOrigins(op->getSubExpr(), depth + 1);
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      const clang::Expr *base = subscript->getBase()->IgnoreParenImpCasts();
      return base->getType()->isArrayType() ? objectOrigins(base, depth + 1)
                                            : valueOrigins(base, depth + 1);
    }
    if (llvm::isa<clang::CXXThisExpr>(e))
      found.insert({.kind = Origin::Kind::This});
    else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
             call != nullptr && call->isGLValue())
      return callOrigins(*call, call->getType(), depth + 1);
    return found;
  }

  /// Amendment 20: what the result of `call`, a pointer or a reference to a
  /// `pointee`, is an address in: the object or an argument whose own bytes
  /// hold the `pointee` (a `std::array`'s element, a short string's
  /// characters), but not one that owns it in a block, whose pointers are
  /// references (RFC 0058). Of a function of the program with a body here,
  /// what it returns; of the C library's, what the table says.
  std::set<Origin> callOrigins(const clang::CallExpr &call,
                               clang::QualType pointee, unsigned depth) const {
    std::set<Origin> found;
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (tracked || callee == nullptr || depth > 12)
      return found;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(callee);
    const bool instance = method != nullptr && method->isInstance();
    const unsigned first = objectArguments(call);
    const clang::Expr *object = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call))
      object = member->getImplicitObjectArgument();
    else if (instance && first != 0)
      object = call.getArg(0);
    const auto from = [&](const clang::Expr &given) {
      return given.getType()->isPointerType()
                 ? valueOrigins(&given, depth + 1)
                 : objectOrigins(&given, depth + 1);
    };

    const clang::FunctionDecl *definition = nullptr;
    if (!isLibrary(*callee) && callee->hasBody(definition) &&
        !definition->isDependentContext() &&
        (method == nullptr || !method->isVirtual())) {
      for (const Origin &origin : returnedBy(*definition)) {
        const auto *parameter =
            llvm::dyn_cast_or_null<clang::ParmVarDecl>(origin.variable);
        // (What a lambda returns of a local that it captured.)
        if (const std::optional<bool> referred =
                capturedIn(method, origin.variable)) {
          if (*referred)
            found.insert(origin);
          else if (object != nullptr)
            found.merge(from(*object));
          continue;
        }
        if (origin.kind == Origin::Kind::This && object != nullptr)
          found.merge(from(*object));
        else if (origin.kind == Origin::Kind::Parameter &&
                 parameter != nullptr &&
                 first + parameter->getFunctionScopeIndex() < call.getNumArgs())
          found.merge(
              from(*call.getArg(first + parameter->getFunctionScopeIndex())));
      }
      return found;
    }
    if (callee->isExternC()) {
      const clang::Expr *into = resultArgument(call);
      return into == nullptr ? found : from(*into);
    }
    CxxKinds kinds(ast);
    // (`std::ranges::find` is an object with nothing in it.)
    if (object != nullptr && (!isLibrary(*callee) || method == nullptr ||
                              !method->getParent()->isEmpty())) {
      const clang::QualType type = object->getType()->isPointerType()
                                       ? object->getType()->getPointeeType()
                                       : object->getType();
      if (!object->getType()->isPointerType() && kinds.tracked(type))
        found = viewOrigins(*object, pointee, depth + 1);
      return found.empty() && inside(kinds, type, pointee) ? from(*object)
                                                           : found;
    }
    // (`std::get_if<int>(&v)`; `std::find(p, q, x)` returns no `x`.)
    bool pointers = false;
    for (const bool pointer : {true, false})
      for (unsigned i = first;
           i < call.getNumArgs() && i - first < callee->getNumParams() &&
           (pointer || !pointers);
           ++i) {
        const clang::QualType type = callee->getParamDecl(i - first)->getType();
        if ((pointer ? type->isPointerType() : type->isReferenceType()) &&
            inside(kinds, type->getPointeeType(), pointee)) {
          pointers |= pointer;
          found.merge(from(*call.getArg(i)));
        }
      }
    return found;
  }

  /// Whether `method`, of a lambda, captured `variable`, and by reference.
  static std::optional<bool> capturedIn(const clang::CXXMethodDecl *method,
                                        const clang::VarDecl *variable) {
    if (method == nullptr || variable == nullptr ||
        !method->getParent()->isLambda())
      return std::nullopt;
    for (const clang::LambdaCapture &capture : method->getParent()->captures())
      if (capture.capturesVariable() && capture.getCapturedVar() == variable)
        return capture.getCaptureKind() == clang::LCK_ByRef;
    return std::nullopt;
  }

  /// RFC 0048, amendment 33: what a `pointee` that `given`, a view, leads to
  /// is an address in: the bytes of what the view was made from
  /// (`std::span(names)`, `names | std::views::reverse`, their iterators).
  std::set<Origin> viewOrigins(const clang::Expr &given,
                               clang::QualType pointee, unsigned depth) const {
    std::set<Origin> found;
    if (depth > 12)
      return found;
    const clang::Expr *view = given.IgnoreParenImpCasts();
    for (;;) {
      if (const auto *made =
              llvm::dyn_cast<clang::MaterializeTemporaryExpr>(view))
        view = made->getSubExpr()->IgnoreParenImpCasts();
      else if (const auto *bound =
                   llvm::dyn_cast<clang::CXXBindTemporaryExpr>(view))
        view = bound->getSubExpr()->IgnoreParenImpCasts();
      else if (const auto *cleanups =
                   llvm::dyn_cast<clang::ExprWithCleanups>(view))
        view = cleanups->getSubExpr()->IgnoreParenImpCasts();
      else if (const auto *cast =
                   llvm::dyn_cast<clang::CXXFunctionalCastExpr>(view))
        view = cast->getSubExpr()->IgnoreParenImpCasts();
      else
        break;
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(view)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      return variable != nullptr && variable->hasLocalStorage() &&
                     variable->hasInit() &&
                     !llvm::isa<clang::ParmVarDecl>(variable)
                 ? viewOrigins(*variable->getInit(), pointee, depth + 1)
                 : found;
    }
    CxxKinds kinds(ast);
    const auto from = [&](const clang::Expr &part) {
      const clang::QualType type = part.getType();
      if (type->isPointerType()) {
        if (inside(kinds, type->getPointeeType(), pointee))
          found.merge(valueOrigins(&part, depth + 1));
      } else {
        std::set<Origin> led;
        if (kinds.tracked(type))
          led = viewOrigins(part, pointee, depth + 1);
        if (led.empty() && part.IgnoreParenImpCasts()->isGLValue() &&
            inside(kinds, type, pointee))
          led = objectOrigins(&part, depth + 1);
        found.merge(led);
      }
    };
    if (const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(view))
      for (const clang::Expr *argument : construct->arguments())
        from(*argument);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(view)) {
      if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call))
        from(*member->getImplicitObjectArgument());
      for (const clang::Expr *argument : call->arguments())
        from(*argument);
    }
    return found;
  }

  /// Whether a pointer to a `pointee` in the bytes of an object of `type` is
  /// kept as an address in it: not one into storage that changes type in
  /// place, which is stored nowhere (the flow's `switchingStore`).
  bool inside(CxxKinds &kinds, clang::QualType type,
              clang::QualType pointee) const {
    if (!kinds.holdsInside(type, pointee))
      return false;
    const clang::QualType as =
        storedAs.isNull() ? clang::QualType() : storedAs->getPointeeType();
    return as.isNull() || (as.isConstQualified() && !kinds.holdsPointer(as)) ||
           clang::ASTContext::hasSameUnqualifiedType(type.getNonReferenceType(),
                                                     as) ||
           !kinds.switchesFor(type, as);
  }

  /// What a pointer or a reference that `definition` returns is an address
  /// in: its object, or what a parameter refers to.
  const std::set<Origin> &
  returnedBy(const clang::FunctionDecl &definition) const {
    const auto [found, inserted] = bodies->returned.try_emplace(&definition);
    if (!inserted)
      return found->second;
    Kept within(ast, definition, safe, nullptr, nullptr);
    within.bodies = bodies;
    localValues(definition.getBody(), within.assigned);
    std::set<Origin> all;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr || llvm::isa<clang::LambdaExpr>(statement))
        return;
      if (const auto *returns = llvm::dyn_cast<clang::ReturnStmt>(statement);
          returns != nullptr && returns->getRetValue() != nullptr)
        all.merge(definition.getReturnType()->isPointerType()
                      ? within.valueOrigins(returns->getRetValue())
                      : within.objectOrigins(returns->getRetValue()));
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    if (definition.getReturnType()->isPointerType() ||
        definition.getReturnType()->isReferenceType())
      visit(definition.getBody(), visit);
    return bodies->returned[&definition] = std::move(all);
  }

  static bool standardKeeps(const clang::FunctionDecl &callee) {
    return isStandard(callee) && core::LibrarySpec::shipped().functionIs(
                                     CxxKinds::qualifiedName(callee), "keeps");
  }

  /// The object that an element which a function of the library gives is a
  /// part of (`names[key]`, `v.back()`, `std::get<0>(p)`); null if that is a
  /// view, or a function of the program gives it.
  static const clang::Expr *partOf(const clang::CallExpr &call) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || !isLibrary(*callee))
      return nullptr;
    const clang::Expr *object = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call))
      object = member->getImplicitObjectArgument();
    else if (call.getNumArgs() == 1 ||
             llvm::isa<clang::CXXOperatorCallExpr>(call))
      object = call.getArg(0);
    return object == nullptr || object->getType()->isPointerType() ||
                   CxxKinds::pointerClass(object->getType())
               ? nullptr
               : object;
  }

  /// Whether `stored` is a part of a local, or a local container of the
  /// library, whose borrows the flow follows (RFC 0052, amendment 7;
  /// RFC 0053): what is stored there is kept nowhere. An element that a
  /// function of the library gives (`names[key]`, `v.back()`,
  /// `std::get<0>(p)`) is a part of what it is given, unless that is a view.
  static bool followed(const clang::Expr *stored) {
    while (stored != nullptr) {
      stored = stored->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(stored)) {
        if (member->isArrow())
          return false;
        stored = member->getBase();
      } else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(stored);
                 element != nullptr && element->getBase()
                                           ->IgnoreParenImpCasts()
                                           ->getType()
                                           ->isArrayType()) {
        stored = element->getBase();
      } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stored)) {
        stored = partOf(*call);
      } else {
        break;
      }
    }
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(stored);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable != nullptr && variable->hasLocalStorage() &&
           !variable->getType()->isReferenceType() &&
           !variable->getType()->isPointerType();
  }

  void keep(const std::set<Origin> &origins, clang::SourceLocation at,
            const std::string &where) {
    for (const Origin &origin : origins)
      kept(origin, at, where);
  }

  void place(const clang::VarDecl &variable) {
    for (const auto *annotate : variable.specific_attrs<clang::AnnotateAttr>())
      if (annotate->getAnnotation().starts_with(PlacedAnnotation))
        return;
    const std::string text =
        PlacedAnnotation.str() + " " +
        variable.getType().getCanonicalType().getUnqualifiedType().getAsString(
            ast.getPrintingPolicy());
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto &mutableVariable = const_cast<clang::VarDecl &>(variable);
    mutableVariable.addAttr(
        clang::AnnotateAttr::CreateImplicit(ast, text, nullptr, 0));
    // A local that is returned by value is copied out of its block.
    if (variable.isNRVOVariable())
      mutableVariable.setNRVOVariable(false);
  }

  void kept(const Origin &origin, clang::SourceLocation at,
            const std::string &where) {
    using Kind = Origin::Kind;
    const auto *parameter =
        llvm::dyn_cast_or_null<clang::ParmVarDecl>(origin.variable);
    // (A parameter of a lambda in the function may name what ends first.)
    if (inOwn &&
        (origin.kind == Kind::This ||
         (parameter != nullptr && parameter->getDeclContext() == &function)))
      return;
    // RFC 0053, amendment 171: the object borrows it, as the parameter says.
    if (inMade && parameter != nullptr &&
        llvm::isa<clang::CXXConstructorDecl>(function) &&
        parameter->getDeclContext() == &function &&
        parameter->hasAttr<clang::LifetimeBoundAttr>())
      return;
    if (collected != nullptr) {
      if (origin.kind == Kind::Parameter && parameter != nullptr)
        collected->insert(parameter);
      else if (origin.kind == Kind::This)
        collected->insert(nullptr);
      return;
    }
    if (origin.kind == Kind::Local && parameter == nullptr &&
        origin.variable != nullptr &&
        origin.variable->getTLSKind() == clang::VarDecl::TLS_None) {
      place(*origin.variable);
      return;
    }
    if (report == nullptr || !safe)
      return;
    const unsigned line = ast.getSourceManager().getPresumedLineNumber(at);
    if (!reported.insert({origin, line}).second)
      return;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    std::string message;
    std::string note;
    switch (origin.kind) {
    case Kind::Parameter:
      // (What `main` is given lives as long as the program.)
      if (parameter == nullptr || keeps(parameter->getType()) ||
          generic(*parameter) || function.isMain() || calledOnly(*parameter))
        return;
      message = "the address of '" + parameter->getNameAsString() +
                "' is kept by " + where + ", and '" +
                function.getNameAsString() + "' only borrows it";
      if (hasAnnotation(annotationsOf(parameter->getType(), ast),
                        BorrowedAnnotation)) {
        note =
            "the parameter says WEAVEC_BORROWED: write WEAVEC_ESCAPES in its "
            "place if '" +
            function.getNameAsString() + "' keeps it";
        break;
      }
      if (fixes != nullptr)
        fixes->want(at, {.kind = Want::Kind::Escapes,
                         .declaration = parameter,
                         .expression = nullptr,
                         .keeper = keeper,
                         .subjects = {},
                         .description = letting});
      note = "declare the parameter WEAVEC_ESCAPES (after its '*' or '&') "
             "if '" +
             function.getNameAsString() +
             "' keeps it; a caller's local then lives in typed memory";
      if (inMade && llvm::isa<clang::CXXConstructorDecl>(function))
        note += "; or WEAVEC_LIFETIMEBOUND (after its name), and the object is "
                "a borrow of what it is given";
      break;
    case Kind::This:
      if (method == nullptr || keepsThis(*method) ||
          method->getParent()->isLambda())
        return;
      message = "'this' is kept by " + where + ", and '" +
                function.getNameAsString() + "' only borrows it";
      if (CxxKinds::lendsObject(*method)) {
        note = "'" + function.getNameAsString() +
               "', or one that it overrides, says WEAVEC_BORROWED after its "
               "parameter list: leave it out if the object is kept";
        break;
      }
      if (fixes != nullptr)
        fixes->want(at, {.kind = Want::Kind::Escapes,
                         .declaration = &function,
                         .expression = nullptr,
                         .keeper = nullptr,
                         .subjects = {},
                         .description = letting});
      note = llvm::isa<clang::CXXDestructorDecl>(method)
                 ? "the object ends here: what keeps its address must let go "
                   "of it first, or only borrow it"
                 : "write WEAVEC_ESCAPES after the parameter list of '" +
                       function.getNameAsString() + "'";
      if (const clang::CXXRecordDecl *of = method->getParent();
          !llvm::isa<clang::CXXDestructorDecl>(method) && of != nullptr &&
          CxxKinds(ast).aliasable(of))
        note += ", or declare '" + of->getNameAsString() + "' WEAVEC_ALIASED";
      break;
    case Kind::Temporary:
      message = "a temporary is kept by " + where;
      note = "keep a local, which then lives in typed memory, or an object "
             "of the heap";
      break;
    case Kind::Local:
      if (origin.variable == nullptr)
        return;
      message = parameter != nullptr
                    ? "the address of '" + parameter->getNameAsString() +
                          "', a parameter taken by value, is kept by " + where
                    : "'" + origin.variable->getNameAsString() +
                          "' is thread_local, and its address is kept by " +
                          where;
      note = parameter != nullptr
                 ? "take it by reference and declare it WEAVEC_ESCAPES, or "
                   "move it into what keeps it"
                 : "keep an object of the heap or a global instead";
      break;
    }
    (*report)(at, "escape", message, at, note);
  }
};

} // namespace

const clang::VarDecl *localPointer(const clang::Expr *expression) {
  const auto *named =
      llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParenImpCasts());
  const auto *variable = named != nullptr
                             ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                             : nullptr;
  return variable != nullptr && variable->hasLocalStorage() &&
                 variable->getType()->isPointerType()
             ? variable
             : nullptr;
}

void localValues(const clang::Stmt *statement, LocalValues &values,
                 llvm::DenseSet<const clang::VarDecl *> *stepped) {
  if (statement == nullptr)
    return;
  const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(statement);
  if (op != nullptr && op->getOpcode() == clang::BO_Assign)
    if (const clang::VarDecl *variable = localPointer(op->getLHS()))
      values[variable].push_back(op->getRHS());
  if (stepped != nullptr &&
      ((unary != nullptr && unary->isIncrementDecrementOp()) ||
       (op != nullptr && (op->getOpcode() == clang::BO_AddAssign ||
                          op->getOpcode() == clang::BO_SubAssign))))
    if (const clang::VarDecl *variable =
            localPointer(unary != nullptr ? unary->getSubExpr() : op->getLHS()))
      stepped->insert(variable);
  if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement))
    for (const clang::Decl *each : declaration->decls())
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
          variable != nullptr && variable->hasInit() &&
          variable->hasLocalStorage() && variable->getType()->isPointerType())
        values[variable].push_back(variable->getInit());
  for (const clang::Stmt *child : statement->children())
    localValues(child, values, stepped);
}

void keptAddresses(clang::ASTContext &ast, const clang::FunctionDecl &function,
                   bool safe, const RuleReport *report, FixPlanner *fixes) {
  if (!function.hasBody() || function.isDependentContext())
    return;
  Kept(ast, function, safe, report, fixes).run();
}

void checkCxx(clang::ASTContext &ast, bool unitSafe, SafeUnit &unit,
              const RuleReport &report, const BoundsRules &bounds) {
  CxxUnit rules(ast, unitSafe, unit, report, bounds);
  rules.TraverseDecl(ast.getTranslationUnitDecl());
  // (What the unit's classes are is said with the rules off too.)
  rules.recordDerived();
  if (threadRules)
    rules.checkClosures();
}

} // namespace weavec::frontend

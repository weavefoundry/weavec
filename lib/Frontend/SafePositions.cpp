//===- SafePositions.cpp - Pointers that may be an array's end --*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A fast unit believes that a pointer to a struct, where a declaration of the
// program gives it, is null or points to an object. A local holds any pointer
// that the function makes, the end of an array too (`end = items + count`), and
// others read it: a lambda that captures it, a function that is given its
// address. What they read is not believed (RFC 0056, amendment 74).
//
//===----------------------------------------------------------------------===//

#include "SafePositions.h"

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/OperationKinds.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/Builtins.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Casting.h"

#include <string>
#include <utility>

namespace weavec::frontend {

/// How far a pointer is followed through the locals that held it.
static constexpr unsigned DeepestLocal = 16;

/// `expression` without what changes nothing of the pointer or the place it
/// is: parentheses, cleanups, a temporary, the marks of the checker.
static const clang::Expr *plain(const clang::Expr *expression) {
  while (true) {
    const clang::Expr *next = expression->IgnoreParens();
    if (const auto *full = llvm::dyn_cast<clang::FullExpr>(next))
      next = full->getSubExpr();
    else if (const auto *made =
                 llvm::dyn_cast<clang::MaterializeTemporaryExpr>(next))
      next = made->getSubExpr();
    else if (const auto *bound =
                 llvm::dyn_cast<clang::CXXBindTemporaryExpr>(next))
      next = bound->getSubExpr();
    else if (const auto *left = llvm::dyn_cast<clang::CXXDefaultArgExpr>(next))
      next = left->getExpr();
    else if (const auto *opaque = llvm::dyn_cast<clang::OpaqueValueExpr>(next);
             opaque != nullptr && opaque->getSourceExpr() != nullptr)
      next = opaque->getSourceExpr();
    else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(next);
             call != nullptr && call->getNumArgs() != 0 &&
             call->getDirectCallee() != nullptr &&
             call->getDirectCallee()->getIdentifier() != nullptr &&
             call->getDirectCallee()->getName().starts_with("__weavec."))
      next = call->getArg(0);
    if (next == expression)
      return next;
    expression = next;
  }
}

/// The class of the object that `call` calls a member function of, or that a
/// function such as `std::get` is given.
static const clang::CXXRecordDecl *objectOf(const clang::CallExpr &call) {
  const clang::Expr *object = nullptr;
  if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call))
    object = member->getImplicitObjectArgument();
  else if (call.getNumArgs() != 0)
    object = call.getArg(0);
  if (object == nullptr)
    return nullptr;
  const clang::QualType type = object->IgnoreParenImpCasts()->getType();
  return type->isPointerType() ? type->getPointeeCXXRecordDecl()
                               : type->getAsCXXRecordDecl();
}

static bool tableSays(const clang::CXXRecordDecl *record, const char *clause) {
  return record != nullptr && isLibrary(*record) &&
         core::LibrarySpec::shipped().classIs(CxxKinds::qualifiedName(*record),
                                              clause);
}

/// Whether an object of `type` is called: a function, a pointer to one, a
/// lambda, an object with an `operator()`.
static bool callable(clang::QualType type) {
  if (type->isFunctionType() || type->isFunctionPointerType() ||
      type->isMemberFunctionPointerType())
    return true;
  const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
  return record != nullptr && record->hasDefinition() &&
         llvm::any_of(record->methods(), [](const clang::CXXMethodDecl *each) {
           return each->getOverloadedOperator() == clang::OO_Call;
         });
}

namespace {

/// `call` of a function of the library: what it calls, by name, and what it is
/// given (without the object that it calls a member function of).
struct LibraryCall {
  const clang::FunctionDecl *callee = nullptr;
  /// The variable that `std::ranges::fill` is, whose class is called.
  const clang::NamedDecl *named = nullptr;
  llvm::ArrayRef<const clang::Expr *> given;
};

} // namespace

static LibraryCall calledBy(const clang::Expr &expression) {
  LibraryCall result;
  if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(&expression)) {
    result.callee = made->getConstructor();
    result.given = {made->getArgs(), made->getNumArgs()};
  } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&expression)) {
    result.callee = call->getDirectCallee();
    result.given = {call->getArgs(), call->getNumArgs()};
    if (llvm::isa<clang::CXXOperatorCallExpr>(call) &&
        llvm::isa_and_nonnull<clang::CXXMethodDecl>(result.callee)) {
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
              call->getArg(0)->IgnoreParenImpCasts()))
        result.named = named->getDecl();
      result.given = result.given.drop_front();
    }
  }
  if (result.callee == nullptr || !isStandard(*result.callee))
    return {};
  if (result.named == nullptr || !isLibrary(*result.named))
    result.named = result.callee;
  return result;
}

/// The argument `number` that the template which `type` is made from was
/// given, if it is a type.
static clang::QualType argumentOf(clang::QualType type, unsigned number) {
  const auto *made =
      llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
          type->getAsCXXRecordDecl());
  if (made == nullptr || made->getTemplateArgs().size() <= number ||
      made->getTemplateArgs()[number].getKind() !=
          clang::TemplateArgument::Type)
    return {};
  return made->getTemplateArgs()[number].getAsType();
}

bool PointerPlaces::keepsObject(const clang::Expr &expression, unsigned index) {
  const LibraryCall call = calledBy(expression);
  if (call.callee == nullptr || index >= call.given.size())
    return false;
  // (A pointer given by value is an iterator, whose range may end there.)
  const clang::QualType by = index < call.callee->getNumParams()
                                 ? call.callee->getParamDecl(index)->getType()
                                 : clang::QualType();
  const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(call.callee);
  if (method != nullptr && method->getOverloadedOperator() == clang::OO_Call &&
      tableSays(method->getParent(), "erased"))
    return true;
  if (by.isNull() || !by->isReferenceType() ||
      !by->getPointeeType()->isPointerType())
    return false;
  const core::LibrarySpec &table = core::LibrarySpec::shipped();
  clang::QualType kept;
  if (method != nullptr && call.named == call.callee) {
    if (!tableSays(method->getParent(), "values") ||
        tableSays(method->getParent(), "positions"))
      return false;
    kept = argumentOf(method->getParent()->getASTContext().getCanonicalTagType(
                          method->getParent()),
                      0);
  } else {
    const std::string name = CxxKinds::qualifiedName(*call.named);
    // `std::fill(items.begin(), items.end(), p)`.
    if (by->isLValueReferenceType() &&
        by->getPointeeType().isConstQualified() &&
        (table.functionIs(name, "writes") || table.functionIs(name, "fills")) &&
        !table.functionIs(name, "compares"))
      return true;
    if (table.functionIs(name, "makes")) {
      const clang::QualType made = call.callee->getReturnType();
      if (tableSays(made->getAsCXXRecordDecl(), "positions"))
        return false;
      kept = argumentOf(made, 0);
    } else {
      // `std::invoke(function, p)`: by a forwarding reference, beside what is
      // called.
      return by->isRValueReferenceType() &&
             llvm::any_of(call.given, [](const clang::Expr *each) {
               return callable(each->IgnoreParenImpCasts()->getType());
             });
    }
  }
  // The pointer itself, or a member of the object that is made of it; a
  // container that is made of it is given a range.
  if (kept.isNull() || kept->isPointerType())
    return true;
  const clang::CXXRecordDecl *record = kept->getAsCXXRecordDecl();
  return record != nullptr && !isLibrary(*record);
}

bool PointerPlaces::isPosition(const clang::MemberExpr &member) const {
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(member.getMemberDecl());
  if (field == nullptr || isLibrary(*field) ||
      field->getType()->isReferenceType())
    return true;
  // (The code of a C function is made before what follows it was read: a load
  // of the member itself asks at the unit's end.)
  if (!ast.getLangOpts().CPlusPlus)
    return field->getType()->isPointerType() &&
           field->getType()->getPointeeType()->isRecordType() &&
           !hasAnnotation(annotationsOf(field->getType(), ast),
                          OwnedAnnotation);
  return isPositionMember(*field, unit, ast);
}

bool PointerPlaces::declares(const clang::Expr &expression) const {
  const clang::Expr *place = plain(&expression)->IgnoreParenImpCasts();
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place))
    return !isPosition(*member);
  const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(place);
  const auto *variable = named != nullptr
                             ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                             : nullptr;
  return variable != nullptr && variable->hasGlobalStorage();
}

bool PointerPlaces::mayEnd(const clang::Expr &expression) {
  const clang::Expr *inner = plain(&expression);
  if (const clang::QualType pointee = inner->getType()->getPointeeType();
      !pointee.isNull() && cutShort(pointee, ast))
    return false;
  return inner->isGLValue() ? place(*inner, 0) : value(*inner, 0);
}

bool PointerPlaces::cutShort(clang::QualType type,
                             const clang::ASTContext &ast) {
  const auto *record = type->getAsRecordDecl();
  return record != nullptr && record->getIdentifier() != nullptr &&
         ast.getSourceManager().isInSystemHeader(record->getLocation()) &&
         core::LibrarySpec::shipped().classIs(
             record->getQualifiedNameAsString(), "cut");
}

bool PointerPlaces::value(const clang::Expr &expression, unsigned depth) {
  if (depth > DeepestLocal)
    return true;
  const clang::Expr *inner = plain(&expression);
  if (inner->isGLValue())
    return place(*inner, depth + 1);
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(inner)) {
    switch (cast->getCastKind()) {
    case clang::CK_LValueToRValue:
      return place(*cast->getSubExpr(), depth + 1);
    case clang::CK_NoOp:
    case clang::CK_DerivedToBase:
    case clang::CK_UncheckedDerivedToBase:
      return value(*cast->getSubExpr(), depth + 1);
    // (Any other conversion asks the runtime whether an object is there.)
    case clang::CK_ArrayToPointerDecay:
    case clang::CK_NullToPointer:
    case clang::CK_BitCast:
    case clang::CK_BaseToDerived:
    case clang::CK_Dynamic:
      return false;
    default:
      return true;
    }
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(inner)) {
    if (unary->getOpcode() != clang::UO_AddrOf)
      return true;
    const clang::Expr *of = plain(unary->getSubExpr());
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(of)) {
      clang::Expr::EvalResult index;
      const clang::ConstantArrayType *array = ast.getAsConstantArrayType(
          element->getBase()->IgnoreParenImpCasts()->getType());
      return array == nullptr || element->getIdx()->isValueDependent() ||
             !element->getIdx()->EvaluateAsInt(index, ast) ||
             index.Val.getInt().isNegative() ||
             index.Val.getInt().getLimitedValue() >= array->getZExtSize();
    }
    const auto *through = llvm::dyn_cast<clang::UnaryOperator>(of);
    return through != nullptr && through->getOpcode() == clang::UO_Deref &&
           value(*through->getSubExpr(), depth + 1);
  }
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(inner))
    return (binary->getOpcode() != clang::BO_Comma &&
            binary->getOpcode() != clang::BO_Assign) ||
           value(*binary->getRHS(), depth + 1);
  if (const auto *either =
          llvm::dyn_cast<clang::AbstractConditionalOperator>(inner))
    return value(*either->getTrueExpr(), depth + 1) ||
           value(*either->getFalseExpr(), depth + 1);
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(inner))
    return result(*call, depth + 1);
  return !llvm::isa<clang::CXXThisExpr, clang::CXXNewExpr,
                    clang::CXXNullPtrLiteralExpr, clang::GNUNullExpr,
                    clang::ImplicitValueInitExpr,
                    clang::CXXScalarValueInitExpr>(inner);
}

bool PointerPlaces::place(const clang::Expr &expression, unsigned depth) {
  if (depth > DeepestLocal)
    return true;
  const clang::Expr *inner = plain(&expression);
  if (!inner->isGLValue())
    return value(*inner, depth + 1);
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(inner))
    return cast->getCastKind() != clang::CK_NoOp ||
           place(*cast->getSubExpr(), depth + 1);
  if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(inner)) {
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable == nullptr || local(*variable, depth + 1);
  }
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(inner))
    return isPosition(*member);
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(inner))
    return unary->getOpcode() != clang::UO_Deref ||
           pointee(*unary->getSubExpr(), depth + 1);
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(inner))
    return pointee(*subscript->getBase(), depth + 1);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(inner))
    return (binary->getOpcode() != clang::BO_Comma &&
            binary->getOpcode() != clang::BO_Assign) ||
           (binary->getOpcode() == clang::BO_Comma
                ? place(*binary->getRHS(), depth + 1)
                : place(*binary->getLHS(), depth + 1));
  if (const auto *either =
          llvm::dyn_cast<clang::AbstractConditionalOperator>(inner))
    return place(*either->getTrueExpr(), depth + 1) ||
           place(*either->getFalseExpr(), depth + 1);
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(inner))
    return result(*call, depth + 1);
  return true;
}

/// Whether `call` makes a block, whose elements are compared where they are
/// stored, or gives the elements of a container.
static bool givesElements(const clang::CallExpr &call) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (callee == nullptr)
    return false;
  if (llvm::isa<clang::CXXMethodDecl>(callee)) {
    const clang::CXXRecordDecl *object = objectOf(call);
    return tableSays(object, "values") && !tableSays(object, "positions");
  }
  const std::optional<core::LibraryMatch> row =
      libraryRowOf(*callee, call.getNumArgs());
  return row.has_value() && row->entry->owned;
}

bool PointerPlaces::pointee(const clang::Expr &pointer, unsigned depth) {
  if (depth > DeepestLocal)
    return true;
  const clang::Expr *inner = plain(&pointer);
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(inner)) {
    switch (cast->getCastKind()) {
    // (An element of an array is declared to be a pointer to one object:
    // SafeBounds compares what is stored in a local array.)
    case clang::CK_ArrayToPointerDecay:
    case clang::CK_NullToPointer:
      return false;
    case clang::CK_NoOp:
    case clang::CK_BitCast:
      return pointee(*cast->getSubExpr(), depth + 1);
    case clang::CK_LValueToRValue:
      return pointeeOfPlace(*cast->getSubExpr(), depth + 1);
    default:
      return true;
    }
  }
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(inner)) {
    if (unary->isIncrementDecrementOp())
      return pointeeOfPlace(*unary->getSubExpr(), depth + 1);
    return unary->getOpcode() != clang::UO_AddrOf ||
           place(*unary->getSubExpr(), depth + 1);
  }
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(inner);
      binary != nullptr && binary->isAdditiveOp())
    return pointee(binary->getLHS()->getType()->isPointerType()
                       ? *binary->getLHS()
                       : *binary->getRHS(),
                   depth + 1);
  if (const auto *either =
          llvm::dyn_cast<clang::AbstractConditionalOperator>(inner))
    return pointee(*either->getTrueExpr(), depth + 1) ||
           pointee(*either->getFalseExpr(), depth + 1);
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(inner))
    return !givesElements(*call);
  return !llvm::isa<clang::CXXNullPtrLiteralExpr>(inner);
}

bool PointerPlaces::pointeeOfPlace(const clang::Expr &expression,
                                   unsigned depth) {
  const clang::Expr *named = plain(&expression)->IgnoreParens();
  const clang::ValueDecl *declared = nullptr;
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(named))
    declared = member->getMemberDecl();
  else if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(named))
    declared = name->getDecl();
  if (declared == nullptr)
    return true;
  // (What an owner points to is a block, never a local.)
  if (hasAnnotation(annotationsOf(declared->getType(), ast), OwnedAnnotation))
    return false;
  // `for (link = &l->head; *link; link = &(*link)->next)`.
  const auto *variable = llvm::dyn_cast<clang::VarDecl>(declared);
  if (variable == nullptr || !variable->hasLocalStorage() ||
      !variable->getType()->isPointerType() ||
      llvm::isa<clang::ParmVarDecl>(variable))
    return true;
  const auto [known, added] = answers.try_emplace(variable, false);
  if (!added)
    return known->second;
  const Values values = valuesOf(*variable);
  const bool found =
      values.any || llvm::any_of(values.given, [&](const clang::Expr *each) {
        return pointee(*each, depth + 1);
      });
  return answers[variable] = found;
}

bool PointerPlaces::result(const clang::CallExpr &call, unsigned depth) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  // (What the program's functions return is compared there.)
  if (callee == nullptr || !isLibrary(*callee))
    return call.isGLValue();
  switch (callee->getBuiltinID()) {
  case clang::Builtin::BImove:
  case clang::Builtin::BIforward:
  case clang::Builtin::BIforward_like:
  case clang::Builtin::BIas_const:
    return call.getNumArgs() == 0 || place(*call.getArg(0), depth + 1);
  default:
    break;
  }
  const clang::CXXRecordDecl *object = objectOf(call);
  if (tableSays(object, "positions"))
    return true;
  // (What an iterator is at is an element of what gave it.)
  if (callee->getOverloadedOperator() == clang::OO_Star &&
      call.getNumArgs() == 1)
    if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(
            call.getArg(0)->IgnoreParenImpCasts()))
      if (const auto *iterator =
              llvm::dyn_cast<clang::VarDecl>(name->getDecl());
          iterator != nullptr && iterator->getInit() != nullptr)
        if (const auto *from = llvm::dyn_cast<clang::CallExpr>(
                plain(iterator->getInit())->IgnoreParenImpCasts());
            from != nullptr && from != &call &&
            tableSays(objectOf(*from), "positions"))
          return true;
  const bool element =
      llvm::isa<clang::CXXMethodDecl>(callee) ||
      (object != nullptr && isLibrary(*object) && call.isGLValue());
  if (!element)
    return true;
  // An element of a container or what an iterator is at; `p.get()`.
  return !call.isGLValue() &&
         callee->getOverloadedOperator() != clang::OO_Arrow &&
         !tableSays(object, "apart");
}

bool PointerPlaces::local(const clang::VarDecl &variable, unsigned depth) {
  if (variable.hasGlobalStorage())
    return false;
  const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(&variable);
  if (variable.getType()->isReferenceType())
    return parameter != nullptr || variable.getInit() == nullptr ||
           place(*variable.getInit(), depth + 1);
  // A bound that the declaration states may be 0.
  if (parameter != nullptr &&
      variable.getType()->getAs<clang::AttributedType>() != nullptr)
    return true;
  // (While it is asked about, `p = p->next` says nothing else of it.)
  const auto [known, added] = answers.try_emplace(&variable, false);
  if (!added)
    return known->second;
  const Values values = valuesOf(variable);
  const bool found = values.any || values.stepped ||
                     llvm::any_of(values.given, [&](const clang::Expr *each) {
                       return value(*each, depth + 1);
                     });
  return answers[&variable] = found;
}

namespace {

/// Reads what each local pointer of a function is given.
template <typename Values>
class ValueReader final : public CodeVisitor<ValueReader<Values>> {
public:
  explicit ValueReader(llvm::DenseMap<const clang::VarDecl *, Values> &locals)
      : locals(locals) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  static bool shouldVisitImplicitCode() { return true; }
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (variable->getType()->isPointerType() && variable->hasLocalStorage() &&
        variable->getInit() != nullptr &&
        !llvm::isa<clang::ParmVarDecl>(variable))
      locals[variable].given.push_back(variable->getInit());
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *assign) {
    if (assign->isAssignmentOp())
      if (const clang::VarDecl *variable = note(assign->getLHS())) {
        if (assign->isCompoundAssignmentOp())
          locals[variable].stepped = true;
        else
          locals[variable].given.push_back(assign->getRHS());
      }
    return true;
  }
  bool VisitUnaryOperator(clang::UnaryOperator *step) {
    if (step->isIncrementDecrementOp())
      if (const clang::VarDecl *variable = note(step->getSubExpr()))
        locals[variable].stepped = true;
    return true;
  }
  bool VisitImplicitCastExpr(clang::ImplicitCastExpr *cast) {
    // (Read, or lent as `const`.)
    if (cast->getCastKind() == clang::CK_LValueToRValue ||
        (cast->getCastKind() == clang::CK_NoOp &&
         cast->getType().isConstQualified()))
      note(cast->getSubExpr());
    return true;
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *name) {
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(name->getDecl());
        variable != nullptr && variable->getType()->isPointerType() &&
        !accounted.contains(name) && !variable->getType().isConstQualified())
      unknown.push_back({name, variable});
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  void finish() {
    for (const auto &[name, variable] : unknown)
      if (!accounted.contains(name))
        locals[variable].any = true;
  }

private:
  llvm::DenseMap<const clang::VarDecl *, Values> &locals;
  llvm::DenseSet<const clang::DeclRefExpr *> accounted;
  llvm::SmallVector<
      std::pair<const clang::DeclRefExpr *, const clang::VarDecl *>, 16>
      unknown;

  const clang::VarDecl *note(const clang::Expr *place) {
    const auto *name =
        llvm::dyn_cast<clang::DeclRefExpr>(place->IgnoreParens());
    if (name == nullptr)
      return nullptr;
    accounted.insert(name);
    return llvm::dyn_cast<clang::VarDecl>(name->getDecl());
  }
};

} // namespace

const PointerPlaces::Values &
PointerPlaces::valuesOf(const clang::VarDecl &variable) {
  // The outermost function, whose lambdas may assign it.
  const clang::Decl *function = nullptr;
  for (const clang::DeclContext *each = variable.getDeclContext();
       each != nullptr && !each->isFileContext(); each = each->getParent())
    if (const auto *found = llvm::dyn_cast<clang::FunctionDecl>(each))
      function = found;
  if (function != nullptr && read.insert(function).second) {
    ValueReader reader(locals);
    // (The visitor takes what it reads by pointers that are not `const`.)
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    reader.TraverseDecl(const_cast<clang::Decl *>(function));
    reader.finish();
  }
  Values &values = locals[&variable];
  // (One that the walk did not meet, of an instance of a generic lambda.)
  if (values.given.empty() && !llvm::isa<clang::ParmVarDecl>(variable))
    values.any = variable.getInit() != nullptr;
  return values;
}

/// Adds `record` and what an object of it begins with, whose address is its
/// own.
static void addBegun(const clang::RecordDecl *record,
                     llvm::DenseSet<const clang::Decl *> &found) {
  while (record != nullptr) {
    record = record->getDefinition();
    if (record == nullptr || record->isInvalidDecl() ||
        !found.insert(record->getCanonicalDecl()).second)
      return;
    if (const auto *made = llvm::dyn_cast<clang::CXXRecordDecl>(record))
      for (const clang::CXXBaseSpecifier &base : made->bases())
        addBegun(base.getType()->getAsRecordDecl(), found);
    const auto first = record->field_begin();
    record = first == record->field_end() ? nullptr
                                          : first->getType()->getAsRecordDecl();
  }
}

/// Whether an object of `type` holds a pointer, or a reference.
static bool holdsPointer(clang::QualType type, const clang::ASTContext &ast) {
  type = ast.getBaseElementType(type);
  if (type->isAnyPointerType() || type->isReferenceType() ||
      type->isMemberPointerType())
    return true;
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record != nullptr)
    record = record->getDefinition();
  if (record == nullptr || record->isInvalidDecl())
    return false;
  if (const auto *made = llvm::dyn_cast<clang::CXXRecordDecl>(record);
      made != nullptr &&
      (made->isPolymorphic() ||
       llvm::any_of(made->bases(), [&](const clang::CXXBaseSpecifier &base) {
         return holdsPointer(base.getType(), ast);
       })))
    return true;
  return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
    return holdsPointer(field->getType(), ast);
  });
}

/// The type of the elements of `type`, an array or a class that is one alone
/// (`std::array`); null for any other.
static clang::QualType elementOf(clang::QualType type,
                                 const clang::ASTContext &ast) {
  clang::QualType element;
  while (true) {
    if (const clang::ArrayType *array = ast.getAsArrayType(type)) {
      type = element = array->getElementType();
      continue;
    }
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record == nullptr || !record->hasDefinition() || !isLibrary(*record) ||
        record->getNumBases() != 0)
      return element;
    const auto first = record->field_begin();
    if (first == record->field_end() ||
        std::next(first) != record->field_end() ||
        !first->getType()->isArrayType())
      return element;
    type = first->getType();
  }
}

bool PointerPlaces::arrayOfStructs(clang::QualType type,
                                   const clang::ASTContext &ast) {
  const clang::QualType element = elementOf(type, ast);
  return !element.isNull() && element->isRecordType();
}

bool PointerPlaces::endsAtMembers(const clang::MemberExpr &array) const {
  if (!arrayOfStructs(array.getType(), ast))
    return false;
  const clang::Expr *whole = &array;
  while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(whole)) {
    if (member->isArrow())
      return false;
    whole = member->getBase()->IgnoreParenImpCasts();
  }
  return holdsPointer(whole->getType(), ast);
}

void PointerPlaces::findInside() {
  inside.emplace();
  for (const clang::Type *type : ast.getTypes()) {
    const auto *tag = llvm::dyn_cast<clang::RecordType>(type);
    const clang::RecordDecl *record =
        tag != nullptr ? tag->getDecl()->getDefinition() : nullptr;
    if (record == nullptr || record->isInvalidDecl() ||
        record->isDependentContext())
      continue;
    // (One that is an array alone ends where the array does.)
    if (!elementOf(clang::QualType(type, 0), ast).isNull())
      continue;
    for (const clang::FieldDecl *field : record->fields())
      if (const clang::QualType element = elementOf(field->getType(), ast);
          !element.isNull())
        addBegun(element->getAsRecordDecl(), *inside);
  }
}

bool PointerPlaces::endsInside(clang::QualType type) {
  if (!inside.has_value())
    findInside();
  const clang::RecordDecl *record = type->getAsRecordDecl();
  const clang::RecordDecl *defined =
      record != nullptr ? record->getDefinition() : nullptr;
  return defined != nullptr && inside->contains(defined->getCanonicalDecl());
}

} // namespace weavec::frontend

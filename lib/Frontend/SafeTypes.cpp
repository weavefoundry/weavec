//===- SafeTypes.cpp - One of several types in safe code -----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0054, the checker's part. Three forms that pick one of several types
// are checked forms in a safe function, each checked where the type is
// chosen:
//
//   - a tagged union: a union in a struct says which of the struct's fields
//     is its tag (WEAVEC_TAGGED_BY) and each member which values of the tag
//     it is for (WEAVEC_WHEN); a member is used after a comparison of the
//     tag, a store of the tag clears the union, and no address of a member
//     is taken (§3);
//   - a conversion from `void *`, from a struct to a struct that begins
//     with it (C), from a base to a derived class (C++), and C's
//     `container_of`: a question to the runtime, is an object of the target
//     type there (§2);
//   - the layouts the runtime answers from, of the unit's allocated types,
//     its globals and the locals of its safe functions whose address leaves
//     them (§1).
//
// The checker marks each checked form in the function's code before the
// code is made, with a call of a marker GuardInsert expands
// (`__weavec.cast`, `__weavec.member`, `__weavec.tag`). The marks are taken
// out again while the rules read the function, which see the code as it
// was written, and put back after them, for the functions whose code is
// made at the unit's end.
//
//===----------------------------------------------------------------------===//

#include "SafeTypes.h"

#include "CodeVisitor.h"
#include "SafeChanges.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/InferAlloc.h"
#include "clang/AST/Mangle.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/xxhash.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace weavec::frontend {

/// An annotation's arguments, without the implicit wrappers Sema keeps.
static const clang::Expr *bare(const clang::Expr *expression) {
  while (expression != nullptr) {
    if (const auto *constant = llvm::dyn_cast<clang::ConstantExpr>(expression))
      expression = constant->getSubExpr();
    else if (const auto *cast =
                 llvm::dyn_cast<clang::ImplicitCastExpr>(expression))
      expression = cast->getSubExpr();
    else if (const auto *paren = llvm::dyn_cast<clang::ParenExpr>(expression))
      expression = paren->getSubExpr();
    else
      break;
  }
  return expression;
}

static const clang::AnnotateAttr *annotation(const clang::Decl &declaration,
                                             llvm::StringRef name) {
  for (const auto *attribute :
       declaration.specific_attrs<clang::AnnotateAttr>())
    if (attribute->getAnnotation() == name)
      return attribute;
  return nullptr;
}

/// An integer literal as C writes one (with a base prefix and suffixes).
static std::optional<std::uint64_t> literal(llvm::StringRef text) {
  text = text.trim();
  while (!text.empty() && (text.back() == 'u' || text.back() == 'U' ||
                           text.back() == 'l' || text.back() == 'L'))
    text = text.drop_back();
  std::uint64_t value = 0;
  if (text.getAsInteger(0, value))
    return std::nullopt;
  return value;
}

/// Whether `type` holds a pointer, a reference, a member pointer or a
/// `bool` in its own bytes, at any depth.
static bool notPlain(clang::QualType type, unsigned depth = 0) {
  const clang::Type *canonical = type.getCanonicalType().getTypePtr();
  if (depth > 64)
    return true;
  if (canonical->isAnyPointerType() || canonical->isBlockPointerType() ||
      canonical->isMemberPointerType() || canonical->isReferenceType() ||
      canonical->isBooleanType())
    return true;
  if (const auto *array = llvm::dyn_cast<clang::ArrayType>(canonical))
    return notPlain(array->getElementType(), depth + 1);
  if (const auto *atomic = llvm::dyn_cast<clang::AtomicType>(canonical))
    return notPlain(atomic->getValueType(), depth + 1);
  if (const auto *record = canonical->getAsRecordDecl()) {
    const clang::RecordDecl *definition = record->getDefinition();
    if (definition == nullptr)
      return true;
    if (const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(definition)) {
      if (cxx->isDynamicClass())
        return true;
      for (const clang::CXXBaseSpecifier &base : cxx->bases())
        if (notPlain(base.getType(), depth + 1))
          return true;
    }
    return llvm::any_of(definition->fields(), [&](const clang::FieldDecl *f) {
      return notPlain(f->getType(), depth + 1);
    });
  }
  return false;
}

/// A one-byte type a pointer to which views bytes.
static bool byteType(clang::QualType type) {
  const clang::QualType canonical =
      type.getCanonicalType().getUnqualifiedType();
  return canonical->isCharType() ||
         canonical->isSpecificBuiltinType(clang::BuiltinType::UChar) ||
         canonical->isSpecificBuiltinType(clang::BuiltinType::SChar);
}

static const clang::RecordDecl *completeRecord(clang::QualType type) {
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || type->isIncompleteType() || type->isDependentType())
    return nullptr;
  return record->getDefinition();
}

/// Whether `type` is a struct or a class that is not defined here.
static bool opaqueRecord(clang::QualType type) {
  return type->isRecordType() && type->isIncompleteType() &&
         !type->isDependentType();
}

bool allocationCall(const clang::Expr &expression) {
  const auto *call =
      llvm::dyn_cast<clang::CallExpr>(expression.IgnoreParenImpCasts());
  if (call == nullptr)
    return false;
  const clang::FunctionDecl *callee = call->getDirectCallee();
  if (callee == nullptr)
    return false;
  return callee->hasAttr<clang::AllocSizeAttr>() ||
         builtinOf(*callee) == clang::Builtin::BI__builtin_operator_new;
}

//===-- Tagged unions (§3) ------------------------------------------------===//

const clang::Decl &whenHolder(const clang::FieldDecl &member) {
  const clang::RecordDecl *record = completeRecord(member.getType());
  if (!member.isAnonymousStructOrUnion() || record == nullptr ||
      annotation(member, WhenAnnotation) != nullptr)
    return member;
  return *record;
}

std::string memberName(const clang::FieldDecl &member) {
  const clang::FieldDecl *named = &member;
  while (named->isAnonymousStructOrUnion()) {
    const clang::RecordDecl *record = completeRecord(named->getType());
    if (record == nullptr || record->field_empty())
      break;
    named = *record->field_begin();
  }
  return named->getNameAsString();
}

std::optional<TaggedUnion> taggedUnion(const clang::FieldDecl &field) {
  const clang::QualType type = field.getType();
  const clang::RecordDecl *self = completeRecord(type);
  if (self == nullptr || !self->isUnion())
    return std::nullopt;
  const clang::AnnotateAttr *tagged = annotation(field, TaggedByAnnotation);
  if (tagged == nullptr)
    tagged = annotation(*self, TaggedByAnnotation);
  if (tagged == nullptr || tagged->args_size() == 0)
    return std::nullopt;
  TaggedUnion out;
  out.field = &field;
  out.record = field.getParent();
  const auto *text =
      llvm::dyn_cast<clang::StringLiteral>(bare(*tagged->args_begin()));
  if (text == nullptr) {
    out.problem = "'WEAVEC_TAGGED_BY' names no field";
    return out;
  }
  const auto [name, rest] = text->getString().split(',');
  out.tagName = name.trim().str();
  const clang::ASTContext &ast = field.getASTContext();
  if (!rest.trim().empty()) {
    // (Amendment 26: the macro gives its value beside its text.)
    std::optional<std::uint64_t> mask = literal(rest);
    clang::Expr::EvalResult result;
    if (tagged->args_size() > 1)
      if (const clang::Expr *value = bare(*std::next(tagged->args_begin()));
          value != nullptr && value->EvaluateAsInt(result, ast))
        mask = static_cast<std::uint64_t>(wordOf(result.Val.getInt()));
    if (!mask) {
      out.problem = "the mask of 'WEAVEC_TAGGED_BY(" + text->getString().str() +
                    ")' is not an integer constant";
      return out;
    }
    out.mask = *mask;
  }
  for (const clang::FieldDecl *other : out.record->fields())
    if (other->getName() == out.tagName)
      out.tag = other;
  if (out.tag == nullptr || out.tag->isBitField() ||
      !(out.tag->getType()->isIntegerType() ||
        out.tag->getType()->isEnumeralType())) {
    out.problem = "'WEAVEC_TAGGED_BY(" + out.tagName +
                  ")' names no integer field of '" +
                  out.record->getNameAsString() + "'";
    out.tag = nullptr;
    return out;
  }
  out.tagOffset = ast.getFieldOffset(out.tag) / 8;
  out.tagWidth = static_cast<unsigned>(
      ast.getTypeSizeInChars(out.tag->getType()).getQuantity());
  if (out.tagWidth > 8) {
    out.problem = "'" + out.tagName + "' is wider than 64 bits";
    return out;
  }
  if (out.tagWidth < 8)
    out.mask &= (std::uint64_t{1} << (out.tagWidth * 8)) - 1;
  out.unionOffset = ast.getFieldOffset(&field) / 8;
  out.unionSize =
      static_cast<std::uint64_t>(ast.getTypeSizeInChars(type).getQuantity());
  for (const clang::FieldDecl *member : self->fields()) {
    const clang::AnnotateAttr *when =
        annotation(whenHolder(*member), WhenAnnotation);
    if (when == nullptr) {
      if (notPlain(member->getType()) && out.problem.empty())
        out.problem = "'" + memberName(*member) +
                      "' holds a pointer and has no 'WEAVEC_WHEN'";
      continue;
    }
    std::vector<std::uint64_t> &values = out.when[member];
    // (A second one adds to the first.)
    for (const auto *each :
         whenHolder(*member).specific_attrs<clang::AnnotateAttr>())
      for (const clang::Expr *argument : each->args()) {
        if (each->getAnnotation() != when->getAnnotation())
          break;
        clang::Expr::EvalResult result;
        if (!bare(argument)->EvaluateAsInt(result, ast)) {
          out.problem = "the values of 'WEAVEC_WHEN' on '" +
                        memberName(*member) + "' are not constants";
          continue;
        }
        values.push_back(
            static_cast<std::uint64_t>(wordOf(result.Val.getInt())) & out.mask);
      }
  }
  // Two members for one value: only if neither can forge the other's
  // pointers or bools, or they are of one type.
  for (const auto &[a, valuesA] : out.when)
    for (const auto &[b, valuesB] : out.when) {
      if (a >= b || !out.problem.empty())
        continue;
      for (const std::uint64_t value : valuesA)
        if (llvm::is_contained(valuesB, value) &&
            (notPlain(a->getType()) || notPlain(b->getType())) &&
            !clang::ASTContext::hasSameUnqualifiedType(a->getType(),
                                                       b->getType()))
          out.problem = "'" + memberName(*a) + "' and '" + memberName(*b) +
                        "' are both for " + std::to_string(value) +
                        " and one holds a pointer";
    }
  return out;
}

llvm::SmallVector<TaggedUnion, 1> taggedBy(const clang::FieldDecl &field) {
  llvm::SmallVector<TaggedUnion, 1> unions;
  for (const clang::FieldDecl *other : field.getParent()->fields())
    if (other != &field)
      if (auto tagged = taggedUnion(*other);
          tagged && tagged->tag == &field && tagged->problem.empty())
        unions.push_back(*std::move(tagged));
  return unions;
}

const clang::FieldDecl *tagOf(const clang::FieldDecl &field) {
  const auto unions = taggedBy(field);
  return unions.empty() ? nullptr : unions.front().field;
}

/// The member access `member` is of a tagged union's member: the union's
/// field, when `member`'s base selects one.
static const clang::MemberExpr *unionAccess(const clang::MemberExpr &member) {
  const auto *base = llvm::dyn_cast<clang::MemberExpr>(
      member.getBase()->IgnoreParenImpCasts());
  if (base == nullptr)
    return nullptr;
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(base->getMemberDecl());
  if (field == nullptr)
    return nullptr;
  const auto tagged = taggedUnion(*field);
  return tagged && tagged->problem.empty() ? base : nullptr;
}

/// Amendment 35: whether the bytes of the tagged union `field` can be a pointer
/// or a `bool`, so that one that a function was lent must stay what it is.
static bool lendable(const clang::FieldDecl &field) {
  return notPlain(field.getType());
}

/// Whether an object of `type` has such a union in its own bytes.
static bool holdsLendable(clang::QualType type, unsigned depth = 0) {
  type = type.getCanonicalType();
  while (const auto *array =
             llvm::dyn_cast<clang::ArrayType>(type.getTypePtr()))
    type = array->getElementType().getCanonicalType();
  const clang::RecordDecl *record = completeRecord(type);
  if (record == nullptr || depth > 16)
    return false;
  return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
    if (!field->getType()->isUnionType())
      return holdsLendable(field->getType(), depth + 1);
    const auto tagged = taggedUnion(*field);
    return tagged && tagged->problem.empty() && lendable(*field);
  });
}

/// Whether an object of `inside` may be in the own bytes of one of `type`.
static bool mayBeWithin(clang::QualType inside, clang::QualType type,
                        const clang::ASTContext &ast, unsigned depth = 0) {
  while (const auto *array =
             llvm::dyn_cast<clang::ArrayType>(type.getCanonicalType()))
    type = array->getElementType();
  if (inside->isVoidType() || inside->isIncompleteType() || depth > 16 ||
      clang::ASTContext::hasSameUnqualifiedType(inside, type))
    return true;
  const clang::RecordDecl *record = completeRecord(type);
  return record != nullptr &&
         llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
           return mayBeWithin(inside, field->getType(), ast, depth + 1);
         });
}

/// Amendment 50: the member of a tagged union that the local `variable` of a C
/// function is made to point to: `struct list *l = &v->as.list;`. Null for any
/// other local.
static const clang::MemberExpr *memberNamed(const clang::VarDecl &variable) {
  const clang::Expr *init = variable.getInit();
  if (init == nullptr || !variable.hasLocalStorage() ||
      llvm::isa<clang::ParmVarDecl>(variable) ||
      variable.getASTContext().getLangOpts().CPlusPlus)
    return nullptr;
  const auto *address =
      llvm::dyn_cast<clang::UnaryOperator>(init->IgnoreParenImpCasts());
  const auto *member =
      address == nullptr || address->getOpcode() != clang::UO_AddrOf
          ? nullptr
          : llvm::dyn_cast<clang::MemberExpr>(
                address->getSubExpr()->IgnoreParens());
  return member != nullptr && unionAccess(*member) != nullptr ? member
                                                              : nullptr;
}

/// The use of a local in `place`, an object that the local points to or a part
/// of its own bytes: `l->head`, `(*l).items[i]`. Null if there is none.
static const clang::DeclRefExpr *namedIn(const clang::Expr &place) {
  const clang::Expr *at = place.IgnoreParens();
  while (true) {
    const clang::Expr *pointer = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at)) {
      if (!member->isArrow()) {
        at = member->getBase()->IgnoreParens();
        continue;
      }
      pointer = member->getBase();
    } else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(at)) {
      at = element->getBase()->IgnoreParenImpCasts();
      if (!at->getType()->isArrayType())
        return nullptr;
      continue;
    } else if (const auto *star = llvm::dyn_cast<clang::UnaryOperator>(at);
               star != nullptr && star->getOpcode() == clang::UO_Deref) {
      pointer = star->getSubExpr();
    }
    return pointer == nullptr ? nullptr
                              : llvm::dyn_cast<clang::DeclRefExpr>(
                                    pointer->IgnoreParenImpCasts());
  }
}

/// The member of a tagged union whose own bytes `argument` points to:
/// `&v->as.list`, `v->as.text`, `&v->as.list.items`, `&v->as.text[i]`, and by
/// a local that names the member: `l`, `&l->items`.
static const clang::MemberExpr *partOfUnion(const clang::Expr &argument) {
  const clang::Expr *at = argument.IgnoreParenImpCasts();
  const auto through =
      [](const clang::DeclRefExpr *use) -> const clang::MemberExpr * {
    const auto *local = use == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(use->getDecl());
    return local == nullptr ? nullptr : memberNamed(*local);
  };
  if (const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(at);
      use != nullptr && at->getType()->isPointerType())
    return through(use);
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(at);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf)
    at = address->getSubExpr()->IgnoreParens();
  else if (!at->isGLValue() || !at->getType()->isArrayType())
    return nullptr;
  while (true) {
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(at)) {
      at = element->getBase()->IgnoreParenImpCasts();
      if (!at->getType()->isArrayType())
        return nullptr;
      continue;
    }
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(at);
    if (member == nullptr || unionAccess(*member) != nullptr)
      return member;
    if (member->isArrow())
      return through(namedIn(*member));
    at = member->getBase()->IgnoreParens();
  }
}

/// Whether `call`, of the row `match`, leaves a pointer into what argument
/// `index` points to: its result, unless nothing uses it (`unused`), or what it
/// stores (`strtol`'s end).
static bool leavesPointer(const clang::CallExpr &call, unsigned index,
                          bool unused, const core::LibraryMatch &match) {
  const int row = match.rowArgument(index);
  const core::LibraryEntry &entry = *match.entry;
  if (entry.spawns || entry.thread || entry.handler ||
      (!unused && entry.resultOf && std::cmp_equal(*entry.resultOf, row)))
    return true;
  if (const core::LibraryParam *parameter =
          row < 0 ? nullptr : entry.param(static_cast<unsigned>(row));
      parameter != nullptr && parameter->kept)
    return true;
  for (unsigned i = 0; i < entry.params.size(); ++i)
    if (entry.params[i].into && std::cmp_equal(*entry.params[i].into, row))
      if (const int end = match.callArgument(i);
          end < 0 || static_cast<unsigned>(end) >= call.getNumArgs() ||
          !llvm::isa<clang::GNUNullExpr, clang::IntegerLiteral>(
              call.getArg(static_cast<unsigned>(end))->IgnoreParenCasts()))
        return true;
  return false;
}

namespace {
/// The calls whose results nothing uses, in statements that a walk sees before
/// what is in them (`strcpy(v->as.text, s);`).
class UnusedCalls {
public:
  void visit(const clang::Stmt &statement) {
    if (const auto *value = llvm::dyn_cast<clang::StmtExpr>(&statement)) {
      if (const clang::CompoundStmt *body = value->getSubStmt();
          body != nullptr && !body->body_empty())
        given.insert(body->body_back());
    } else if (const auto *compound =
                   llvm::dyn_cast<clang::CompoundStmt>(&statement)) {
      for (const clang::Stmt *each : compound->body())
        if (!given.contains(each))
          add(each);
    } else if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&statement)) {
      add(branch->getThen());
      add(branch->getElse());
    } else if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(&statement)) {
      add(loop->getInit());
      add(loop->getInc());
      add(loop->getBody());
    } else if (const auto *whileLoop =
                   llvm::dyn_cast<clang::WhileStmt>(&statement)) {
      add(whileLoop->getBody());
    } else if (const auto *doLoop = llvm::dyn_cast<clang::DoStmt>(&statement)) {
      add(doLoop->getBody());
    } else if (const auto *label =
                   llvm::dyn_cast<clang::SwitchCase>(&statement)) {
      add(label->getSubStmt());
    }
  }
  [[nodiscard]] bool contains(const clang::CallExpr &call) const {
    return calls.contains(&call);
  }

private:
  std::set<const clang::CallExpr *> calls;
  /// The last statements of statement expressions, which are their values.
  std::set<const clang::Stmt *> given;

  void add(const clang::Stmt *statement) {
    const auto *value = llvm::dyn_cast_or_null<clang::Expr>(statement);
    if (value == nullptr)
      return;
    value = value->IgnoreParens();
    if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(value);
        both != nullptr && both->getOpcode() == clang::BO_Comma) {
      add(both->getLHS());
      add(both->getRHS());
      return;
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(value);
        cast != nullptr && cast->getType()->isVoidType())
      value = cast->getSubExpr()->IgnoreParens();
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(value))
      calls.insert(call);
  }
};
} // namespace

/// Amendment 35: the member of a tagged union that argument `index` of `call`
/// lends the callee for the call (`push(&v->as.list, x)`): the callee does not
/// keep the pointer, and what the call returns does not point into the member
/// itself, or is not used (`unused`).
static const clang::MemberExpr *lentMember(const clang::CallExpr &call,
                                           unsigned index, bool unused,
                                           const clang::ASTContext &ast) {
  if (ast.getLangOpts().CPlusPlus || index >= call.getNumArgs())
    return nullptr;
  const clang::MemberExpr *member = partOfUnion(*call.getArg(index));
  if (member == nullptr)
    return nullptr;
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const auto match = callee != nullptr && callee->getIdentifier() != nullptr
                         ? libraryRowOf(*callee, call.getNumArgs())
                         : std::nullopt;
  if (match && match->entry != nullptr)
    return leavesPointer(call, index, unused, *match) ? nullptr : member;
  const clang::QualType called = call.getCallee()->getType();
  const auto *type =
      called->isPointerType()
          ? called->getPointeeType()->getAs<clang::FunctionProtoType>()
          : nullptr;
  if (type == nullptr)
    return nullptr;
  if (index >= type->getNumParams())
    return callee != nullptr && callee->hasAttr<clang::FormatAttr>() ? member
                                                                     : nullptr;
  const clang::ParmVarDecl *parameter =
      callee != nullptr && index < callee->getNumParams()
          ? callee->getParamDecl(index)
          : nullptr;
  const clang::QualType given =
      parameter != nullptr ? parameter->getType() : type->getParamType(index);
  // (Nothing says what is behind a `void *` in a union. Amendment 56: of
  // numbers, nothing has to: `put(b, address->as.v4, 4)`. A mark's own is
  // lent nothing.)
  if (!given->isPointerType() ||
      (given->getPointeeType()->isVoidType() &&
       (callee == nullptr || callee->isImplicit() ||
        notPlain(member->getType()) ||
        ast.getBaseElementType(member->getType())->isRecordType())) ||
      hasAnnotation(annotationsOf(given, ast), EscapesAnnotation))
    return nullptr;
  const clang::QualType result = call.getType();
  if (!unused && parameter != nullptr &&
      parameter->hasAttr<clang::LifetimeBoundAttr>() &&
      (!result->isPointerType() ||
       mayBeWithin(result->getPointeeType(), member->getType(), ast)))
    return nullptr;
  return member;
}

bool lendsPart(const clang::CallExpr &call, unsigned index,
               const clang::ASTContext &ast) {
  return lentMember(call, index, /*unused=*/false, ast) != nullptr;
}

namespace {
/// Amendment 50: the locals of a function that name members of tagged unions
/// (`memberNamed`) and do nothing else. Each is given its value once, its
/// address is not taken, and it is used to read and write the member in place,
/// or to lend it to a call; and what its own path starts with is not changed.
/// Each use of one is then the path again, with the comparison of the tag.
class MemberNames final : public CodeVisitor<MemberNames> {
public:
  explicit MemberNames(const clang::ASTContext &ast) : ast(ast) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitStmt(clang::Stmt *statement) {
    unused.visit(*statement);
    return true;
  }
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (memberNamed(*variable) != nullptr)
      locals.push_back(variable);
    return true;
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *use) {
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(use->getDecl()))
      uses[variable].push_back(use);
    return true;
  }
  bool VisitImplicitCastExpr(clang::ImplicitCastExpr *cast) {
    if (cast->getCastKind() != clang::CK_LValueToRValue)
      return true;
    if (const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(
            cast->getSubExpr()->IgnoreParens()))
      values.insert(use);
    inPlace(*cast->getSubExpr());
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->isAssignmentOp())
      inPlace(*op->getLHS());
    return true;
  }
  bool VisitUnaryOperator(clang::UnaryOperator *op) {
    if (op->isIncrementDecrementOp())
      inPlace(*op->getSubExpr());
    return true;
  }
  bool VisitUnaryExprOrTypeTraitExpr(clang::UnaryExprOrTypeTraitExpr *size) {
    if (!size->isArgumentType())
      inPlace(*size->getArgumentExpr());
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (lentMember(*call, i, unused.contains(*call), ast) == nullptr)
        continue;
      const clang::Expr *given = call->getArg(i)->IgnoreParenImpCasts();
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(given))
        given = address->getSubExpr();
      if (const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(given))
        placed.insert(use);
      else
        inPlace(*given);
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  /// The locals that are such names.
  [[nodiscard]] llvm::DenseSet<const clang::VarDecl *> results() const {
    llvm::DenseSet<const clang::VarDecl *> found;
    for (const clang::VarDecl *local : locals) {
      const auto named = uses.find(local);
      if (named == uses.end())
        continue;
      if (llvm::all_of(named->second,
                       [&](const clang::DeclRefExpr *use) {
                         return values.contains(use) && placed.contains(use);
                       }) &&
          staysPut(*local))
        found.insert(local);
    }
    return found;
  }

private:
  const clang::ASTContext &ast;
  UnusedCalls unused;
  std::vector<const clang::VarDecl *> locals;
  llvm::DenseMap<const clang::VarDecl *,
                 std::vector<const clang::DeclRefExpr *>>
      uses;
  /// The uses that only read the variable, and those by which what it points to
  /// is read or written in place.
  llvm::DenseSet<const clang::DeclRefExpr *> values;
  llvm::DenseSet<const clang::DeclRefExpr *> placed;

  void inPlace(const clang::Expr &place) {
    if (const clang::DeclRefExpr *use = namedIn(place))
      placed.insert(use);
  }

  /// Whether the path that `local` is given names one pointer at most, a local
  /// that is never changed, and starts with a local.
  [[nodiscard]] bool staysPut(const clang::VarDecl &local) const {
    const clang::Expr *at = memberNamed(local);
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at)) {
      at = member->getBase()->IgnoreParenImpCasts();
      if (member->isArrow() && !llvm::isa<clang::DeclRefExpr>(at))
        return false;
    }
    const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(at);
    const auto *root = use == nullptr
                           ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(use->getDecl());
    if (root == nullptr || !root->hasLocalStorage())
      return false;
    return !root->getType()->isPointerType() ||
           llvm::all_of(uses.lookup(root), [&](const clang::DeclRefExpr *use) {
             return values.contains(use);
           });
  }
};
} // namespace

bool programDefines(const clang::FunctionDecl &function,
                    const clang::ASTContext &ast) {
  const clang::FunctionDecl *definition = nullptr;
  return function.isDefined(definition) &&
         !ast.getSourceManager().isInSystemHeader(definition->getLocation());
}

bool wholeObjects(const clang::Expr &size, clang::QualType type,
                  const clang::ASTContext &ast) {
  if (type->isIncompleteType())
    return false;
  const std::int64_t bytes = ast.getTypeSizeInChars(type).getQuantity();
  clang::Expr::EvalResult value;
  if (size.EvaluateAsInt(value, ast))
    return bytes != 0 && wordOf(value.Val.getInt()) % bytes == 0;
  const auto *op =
      llvm::dyn_cast<clang::BinaryOperator>(size.IgnoreParenImpCasts());
  // (`sizeof *m + n * sizeof m->nodes[0]`, with a flexible array.)
  if (const clang::RecordDecl *record = type->getAsRecordDecl();
      op != nullptr && op->getOpcode() == clang::BO_Add && record != nullptr &&
      record->hasFlexibleArrayMember()) {
    const clang::FieldDecl *last = nullptr;
    for (const clang::FieldDecl *each : record->fields())
      last = each;
    const clang::ArrayType *array =
        last == nullptr ? nullptr : ast.getAsArrayType(last->getType());
    const auto exactly = [&](const clang::Expr &one, const clang::Expr &rest) {
      return one.EvaluateAsInt(value, ast) &&
             wordOf(value.Val.getInt()) == bytes &&
             wholeObjects(rest, array->getElementType(), ast);
    };
    return array != nullptr && (exactly(*op->getLHS(), *op->getRHS()) ||
                                exactly(*op->getRHS(), *op->getLHS()));
  }
  return op != nullptr && op->getOpcode() == clang::BO_Mul &&
         (wholeObjects(*op->getLHS(), type, ast) ||
          wholeObjects(*op->getRHS(), type, ast));
}

bool permutesWhole(const clang::CallExpr &call, const core::LibraryMatch &match,
                   clang::QualType type, const clang::ASTContext &ast) {
  const std::optional<core::LibTerm> &size = match.entry->permutes;
  const int at = size && size->kind == core::LibTerm::Kind::Argument
                     ? match.callArgument(size->arg)
                     : -1;
  return at >= 0 && static_cast<unsigned>(at) < call.getNumArgs() &&
         wholeObjects(*call.getArg(static_cast<unsigned>(at)), type, ast);
}

VoidAccess voidAccess(const clang::CallExpr &call, unsigned argument,
                      const clang::ASTContext &ast) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (callee == nullptr || callee->getIdentifier() == nullptr ||
      llvm::isa<clang::CXXMethodDecl>(callee) || programDefines(*callee, ast) ||
      argument >= call.getNumArgs() ||
      !call.getArg(argument)
           ->IgnoreParenImpCasts()
           ->getType()
           ->isVoidPointerType())
    return VoidAccess::None;
  const auto match = libraryRowOf(*callee, call.getNumArgs());
  const int row = match ? match->rowArgument(argument) : -1;
  if (row < 0 || match->entry == nullptr ||
      static_cast<std::size_t>(row) >= match->entry->params.size())
    return VoidAccess::None;
  using Param = core::LibraryParam;
  const Param &param = match->entry->params[static_cast<std::size_t>(row)];
  if (param.type != Param::Type::Pointer ||
      param.effect != Param::Effect::Borrow || param.scan ||
      match->entry->wide || !(param.bytes || param.string))
    return VoidAccess::None;
  if (param.access == Param::Access::Read)
    return VoidAccess::Read;
  if (param.access != Param::Access::Write &&
      param.access != Param::Access::ReadWrite)
    return VoidAccess::None;
  core::LibTerm::Values values;
  values.argument = [&](unsigned i) -> std::optional<std::int64_t> {
    const int at = match->callArgument(i);
    clang::Expr::EvalResult result;
    if (at >= 0 && static_cast<unsigned>(at) < call.getNumArgs())
      if (const clang::Expr *value = call.getArg(static_cast<unsigned>(at));
          !value->isValueDependent() && value->EvaluateAsInt(result, ast))
        return result.Val.getInt().tryExtValue();
    return std::nullopt;
  };
  return match->entry->fills && match->entry->fills->evaluate(values) == 0
             ? VoidAccess::Read
             : VoidAccess::Write;
}

//===-- Checked conversions (§2.1)
//-----------------------------------------===//

/// Whether a `from` begins `to`: its first member, or its first member's
/// first member (C).
static bool beginsWith(clang::QualType to, clang::QualType from) {
  for (unsigned depth = 0; depth < 16; ++depth) {
    const clang::RecordDecl *record = completeRecord(to);
    if (record == nullptr || record->isUnion() || record->field_empty())
      return false;
    const clang::FieldDecl *first = *record->field_begin();
    if (first->isBitField())
      return false;
    if (clang::ASTContext::hasSameUnqualifiedType(first->getType(), from))
      return true;
    to = first->getType();
  }
  return false;
}

/// Whether `pointer`, or what one of the casts around it converts, points to
/// `member`: to its type, or, for an array, to the type of its elements.
static bool pointsToMember(const clang::Expr &pointer,
                           const clang::FieldDecl &member) {
  const clang::ArrayType *array = member.getType()->getAsArrayTypeUnsafe();
  for (const clang::Expr *at = pointer.IgnoreParens(); at != nullptr;) {
    if (const clang::QualType type = at->getType(); type->isPointerType()) {
      const clang::QualType pointee = type->getPointeeType();
      if (clang::ASTContext::hasSameUnqualifiedType(pointee,
                                                    member.getType()) ||
          (array != nullptr && clang::ASTContext::hasSameUnqualifiedType(
                                   pointee, array->getElementType())))
        return true;
    }
    const auto *cast = llvm::dyn_cast<clang::CastExpr>(at);
    at = cast != nullptr ? cast->getSubExpr()->IgnoreParens() : nullptr;
  }
  return false;
}

bool pointersInside(clang::QualType type) {
  return notPlain(type);
}

std::optional<Conversion> checkedConversion(const clang::CastExpr &cast,
                                            const clang::ASTContext &ast) {
  const bool cxx = ast.getLangOpts().CPlusPlus;
  const clang::Expr *sub = cast.getSubExpr();
  if (cast.getCastKind() == clang::CK_BaseToDerived && cxx) {
    const bool reference = cast.isGLValue();
    const clang::QualType target =
        reference ? cast.getType() : cast.getType()->getPointeeType();
    const clang::QualType source =
        reference ? sub->getType() : sub->getType()->getPointeeType();
    const auto *derived = target->getAsCXXRecordDecl();
    if (derived == nullptr || completeRecord(target) == nullptr)
      return std::nullopt;
    Conversion out;
    out.form = Conversion::Form::Base;
    out.target = target.getUnqualifiedType();
    out.source = source.getUnqualifiedType();
    out.reference = reference;
    // Read through the source's vtable (amendment 3), which only a
    // source with virtual functions has; a downcast from a class without
    // them asks the type records, as C's conversions do.
    const auto *from = source->getAsCXXRecordDecl();
    out.polymorphic = from != nullptr && from->hasDefinition() &&
                      from->getDefinition()->isPolymorphic();
    // The base's offset in the derived class, along the cast's path (from
    // the derived class down).
    const clang::CXXRecordDecl *at = derived->getDefinition();
    std::uint64_t delta = 0;
    for (const clang::CXXBaseSpecifier *base : cast.path()) {
      const auto *next = base->getType()->getAsCXXRecordDecl();
      if (next == nullptr || at == nullptr || base->isVirtual())
        return std::nullopt;
      delta += static_cast<std::uint64_t>(
          ast.getASTRecordLayout(at).getBaseClassOffset(next).getQuantity());
      at = next->getDefinition();
    }
    out.delta = delta;
    return out;
  }
  if (cast.getCastKind() != clang::CK_BitCast ||
      !cast.getType()->isPointerType() || !sub->getType()->isPointerType() ||
      // (Clang's test reads the context, by a reference that is not
      // `const`.)
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      sub->isNullPointerConstant(const_cast<clang::ASTContext &>(ast),
                                 clang::Expr::NPC_ValueDependentIsNotNull))
    return std::nullopt;
  // C++: a `static_cast` or a C cast (not `reinterpret_cast`) from `void *`.
  if (cxx && !llvm::isa<clang::CXXStaticCastExpr, clang::CStyleCastExpr>(cast))
    return std::nullopt;
  const clang::QualType from = sub->getType()->getPointeeType();
  const clang::QualType to = cast.getType()->getPointeeType();
  if (to->isFunctionType() || from->isFunctionType())
    return std::nullopt;
  Conversion out;
  out.target = to.getUnqualifiedType();
  out.source = from.getUnqualifiedType();
  if (from->isVoidType()) {
    if (allocationCall(*sub))
      return std::nullopt;
    // (Amendment 39: or one that only its name is known of here.)
    if (completeRecord(to) != nullptr || opaqueRecord(to)) {
      out.form = Conversion::Form::Void;
      return out;
    }
    // Amendment 23: a pointer (a comparator's `const char *const *`), which
    // the record has by what it points to. C++ reads such memory and does
    // not write it: `const` is a barrier there. Amendment 47: and a `bool`,
    // whose byte is 0 or 1, which the record tells from other bytes.
    if ((to->isPointerType() && (!cxx || to.isConstQualified())) ||
        (to->isBooleanType() && !cxx)) {
      out.form = Conversion::Form::Void;
      return out;
    }
    // (d): a plain scalar (not a pointer, not a `bool`); `const` bytes need
    // no check at all.
    if ((to->isArithmeticType() || to->isEnumeralType()) &&
        !to->isBooleanType() && !to->isIncompleteType() &&
        !(byteType(to) && to.isConstQualified())) {
      out.form = Conversion::Form::Scalar;
      return out;
    }
    return std::nullopt;
  }
  if (cxx)
    return std::nullopt;
  // (b): a struct to a struct that begins with it.
  if (completeRecord(from) != nullptr && completeRecord(to) != nullptr &&
      beginsWith(to, from)) {
    out.form = Conversion::Form::Base;
    return out;
  }
  // (c): container_of, `(D *)((char *)m - offsetof(D, f))` with `f` an `M`
  // and `m` an `M *`.
  if (byteType(from) && completeRecord(to) != nullptr) {
    const auto *minus =
        llvm::dyn_cast<clang::BinaryOperator>(sub->IgnoreParenImpCasts());
    if (minus == nullptr || minus->getOpcode() != clang::BO_Sub)
      return std::nullopt;
    const auto *offset = llvm::dyn_cast<clang::OffsetOfExpr>(
        minus->getRHS()->IgnoreParenImpCasts());
    if (offset == nullptr || offset->getNumComponents() != 1 ||
        offset->getComponent(0).getKind() != clang::OffsetOfNode::Field ||
        !clang::ASTContext::hasSameUnqualifiedType(
            offset->getTypeSourceInfo()->getType(), to))
      return std::nullopt;
    const clang::FieldDecl *member = offset->getComponent(0).getField();
    if (!pointsToMember(*minus->getLHS(), *member))
      return std::nullopt;
    out.form = Conversion::Form::Container;
    out.arithmetic = minus;
    return out;
  }
  return std::nullopt;
}

/// The member whose offset `statement` names.
static const clang::FieldDecl *offsetIn(const clang::Stmt *statement) {
  if (const auto *offset =
          llvm::dyn_cast_or_null<clang::OffsetOfExpr>(statement)) {
    const unsigned last = offset->getNumComponents() - 1;
    return offset->getComponent(last).getKind() == clang::OffsetOfNode::Field
               ? offset->getComponent(last).getField()
               : nullptr;
  }
  if (statement != nullptr)
    for (const clang::Stmt *child : statement->children())
      if (const clang::FieldDecl *member = offsetIn(child))
        return member;
  return nullptr;
}

bool leavesMember(const clang::CastExpr &cast) {
  const clang::QualType to = cast.getType();
  return cast.getCastKind() == clang::CK_BitCast && to->isPointerType() &&
         completeRecord(to->getPointeeType()) != nullptr &&
         cast.getSubExpr()->getType()->isPointerType() &&
         byteType(cast.getSubExpr()->getType()->getPointeeType()) &&
         offsetIn(cast.getSubExpr()) != nullptr;
}

namespace {
/// The structs that the program defines, and between which of them it converts
/// pointers.
class Conversions final : public CodeVisitor<Conversions> {
public:
  explicit Conversions(const clang::ASTContext &ast) : ast(ast) {}

  llvm::SmallVector<clang::QualType, 16> records;
  /// A part, and what it was converted to or from.
  llvm::SmallVector<std::pair<clang::QualType, clang::QualType>, 8> pairs;
  /// The structs that a `void *` was converted to.
  llvm::SmallVector<clang::QualType, 8> untyped;

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitRecordDecl(clang::RecordDecl *record) {
    if (record->isCompleteDefinition())
      records.push_back(ast.getCanonicalTagType(record));
    return true;
  }
  /// (`struct leaf *leaf_of(struct node *n WEAVEC_LIFETIMEBOUND)`: if no node
  /// leads to a leaf by its type, the file that defines the function converts
  /// it.)
  bool VisitFunctionDecl(clang::FunctionDecl *function) {
    const clang::QualType result = function->getReturnType();
    if (function->isDefined() || !result->isPointerType() ||
        result->getPointeeType()->isIncompleteType() ||
        result->getPointeeType()->isFunctionType())
      return true;
    const clang::QualType to =
        ast.getBaseElementType(result->getPointeeType()).getCanonicalType();
    for (const clang::ParmVarDecl *parameter : function->parameters())
      if (const clang::QualType type = parameter->getType();
          type->isPointerType() &&
          parameter->hasAttr<clang::LifetimeBoundAttr>()) {
        llvm::SmallPtrSet<const clang::RecordDecl *, 8> seen;
        if (completeRecord(type->getPointeeType()) != nullptr &&
            !leads(type->getPointeeType(), to, seen))
          pairs.emplace_back(type->getPointeeType(), to);
      }
    return true;
  }
  bool VisitCastExpr(clang::CastExpr *cast) {
    const clang::Expr *sub = cast->getSubExpr();
    if (cast->getCastKind() != clang::CK_BitCast ||
        !cast->getType()->isPointerType() || !sub->getType()->isPointerType() ||
        allocationCall(*sub))
      return true;
    const clang::QualType from = sub->getType()->getPointeeType();
    const clang::QualType to = cast->getType()->getPointeeType();
    if (completeRecord(to) == nullptr)
      return true;
    if (from->isVoidType()) {
      untyped.push_back(to);
    } else if (completeRecord(from) != nullptr) {
      pairs.emplace_back(from, to);
      pairs.emplace_back(to, from);
    } else if (byteType(from)) {
      // (C's container_of.)
      if (const clang::FieldDecl *member = offsetIn(sub))
        pairs.emplace_back(ast.getBaseElementType(member->getType()), to);
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  const clang::ASTContext &ast;

  /// Whether an object of type `from`, or what its pointers lead to, holds a
  /// `to`, as far as the types say.
  bool leads(clang::QualType from, clang::QualType to,
             llvm::SmallPtrSetImpl<const clang::RecordDecl *> &seen) const {
    from = ast.getBaseElementType(from);
    if (clang::ASTContext::hasSameUnqualifiedType(from, to))
      return true;
    if (from->isPointerType())
      return from->isVoidPointerType() ||
             leads(from->getPointeeType(), to, seen);
    const clang::RecordDecl *record = from->getAsRecordDecl();
    if (record == nullptr)
      return false;
    const clang::RecordDecl *definition = record->getDefinition();
    return definition == nullptr ||
           (seen.insert(definition).second &&
            llvm::any_of(definition->fields(),
                         [&](const clang::FieldDecl *field) {
                           return leads(field->getType(), to, seen);
                         }));
  }
};
} // namespace

WholeObjects::WholeObjects(clang::ASTContext &ast) {
  Conversions found(ast);
  for (clang::Decl *each : ast.getTranslationUnitDecl()->decls())
    if (!ast.getSourceManager().isInSystemHeader(each->getLocation()))
      found.TraverseDecl(each);
  const auto add = [&](clang::QualType part, clang::QualType whole) {
    const clang::RecordDecl *key = completeRecord(part);
    whole = whole.getCanonicalType().getUnqualifiedType();
    if (key == nullptr || key == completeRecord(whole))
      return false;
    auto &known = wholes[key];
    if (llvm::is_contained(known, whole))
      return false;
    known.push_back(whole);
    return true;
  };
  for (const auto &[from, to] : found.pairs)
    if (!beginsWith(from, to))
      add(from, to);
  // (What a `void *` was before may be a part of the struct, or the whole that
  // begins with it.)
  for (const clang::QualType type : found.untyped)
    for (const clang::QualType record : found.records) {
      if (beginsWith(record, type))
        add(type, record);
      if (beginsWith(type, record))
        add(record, type);
    }
  for (bool more = true; more;) {
    more = false;
    llvm::SmallVector<const clang::RecordDecl *, 8> parts(
        llvm::make_first_range(wholes));
    for (const clang::RecordDecl *part : parts) {
      const clang::QualType type = ast.getCanonicalTagType(part);
      for (const clang::QualType middle : llvm::to_vector(wholes[part]))
        for (const clang::QualType whole : llvm::to_vector(of(middle)))
          more = add(type, whole) || more;
    }
  }
}

llvm::ArrayRef<clang::QualType> WholeObjects::of(clang::QualType part) const {
  if (part.isNull() || wholes.empty())
    return {};
  const auto known = wholes.find(completeRecord(part));
  return known == wholes.end() ? llvm::ArrayRef<clang::QualType>()
                               : llvm::ArrayRef(known->second);
}

bool convertsAndCalls(const clang::FunctionDecl &function) {
  const auto *body =
      llvm::dyn_cast_or_null<clang::CompoundStmt>(function.getBody());
  if (body == nullptr || body->size() == 0 || body->size() > 4)
    return false;
  const clang::ASTContext &ast = function.getASTContext();
  bool converts = false;
  bool calls = false;
  const std::function<bool(const clang::Stmt *)> plain =
      [&](const clang::Stmt *statement) {
        if (statement == nullptr)
          return true;
        if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(statement))
          converts = converts || checkedConversion(*cast, ast).has_value();
        if (llvm::isa<clang::CallExpr>(statement))
          calls = true;
        if (llvm::isa<clang::IfStmt, clang::ForStmt, clang::WhileStmt,
                      clang::DoStmt, clang::SwitchStmt, clang::GotoStmt>(
                statement))
          return false;
        return llvm::all_of(statement->children(), plain);
      };
  return plain(body) && converts && calls;
}

bool upcastToFirstMember(clang::QualType from, clang::QualType to) {
  return completeRecord(from) != nullptr && completeRecord(to) != nullptr &&
         beginsWith(from, to);
}

//===-- Layouts (§1.1) ----------------------------------------------------===//

TypeLayouts::TypeLayouts(clang::ASTContext &ast, SafeUnit &unit)
    : ast(ast), unit(unit) {}

std::string TypeLayouts::keyOf(clang::QualType type) const {
  type = type.getCanonicalType().getUnqualifiedType();
  std::string &key = keys[type.getTypePtr()];
  if (!key.empty())
    return key;
  if (const auto metadata =
          clang::infer_alloc::getAllocTokenMetadata(type, ast)) {
    key = std::string(metadata->TypeName);
  } else {
    // (One with no size, as Clang spells it where it has one.)
    clang::PrintingPolicy policy(ast.getLangOpts());
    policy.FullyQualifiedName = true;
    policy.SuppressTagKeyword = true;
    key = type.getAsString(policy);
  }
  return key;
}

/// What a type is made of, as text: the identity's input.
std::string TypeLayouts::shape(clang::QualType type, unsigned depth) {
  type = type.getCanonicalType().getUnqualifiedType();
  const clang::Type *canonical = type.getTypePtr();
  if (depth > 64)
    return "?";
  // A pointer by what it points to (its name: what a view of it reads).
  if (canonical->isAnyPointerType() || canonical->isReferenceType())
    return "p(" + keyOf(canonical->getPointeeType()) + ")";
  if (canonical->isBlockPointerType() || canonical->isMemberPointerType())
    return "p";
  if (canonical->isBooleanType())
    return "b";
  if (const auto *array = ast.getAsConstantArrayType(type))
    return "[" + std::to_string(array->getZExtSize()) + "]" +
           shape(array->getElementType(), depth + 1);
  const clang::RecordDecl *record = completeRecord(type);
  if (record == nullptr || type->isIncompleteType())
    return "s" +
           std::to_string(type->isIncompleteType()
                              ? 0
                              : ast.getTypeSizeInChars(type).getQuantity());
  if (const auto found = shapes.find(canonical); found != shapes.end())
    return found->second;
  const clang::ASTRecordLayout &layout = ast.getASTRecordLayout(record);
  std::string out = record->isUnion() ? "u{" : "{";
  if (const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(record)) {
    if (cxx->isDynamicClass())
      out += 'v';
    for (const clang::CXXBaseSpecifier &base : cxx->bases())
      if (const auto *decl = base.getType()->getAsCXXRecordDecl();
          decl != nullptr && !base.isVirtual())
        out += std::to_string(layout.getBaseClassOffset(decl).getQuantity()) +
               ":" + shape(base.getType(), depth + 1) + ",";
  }
  for (const clang::FieldDecl *field : record->fields())
    out += std::to_string(ast.getFieldOffset(field) / 8) + ":" +
           (field->isBitField() ? "s0" : shape(field->getType(), depth + 1)) +
           ",";
  out += "}" + std::to_string(ast.getTypeSizeInChars(type).getQuantity());
  shapes[canonical] = out;
  return out;
}

/// A pointer type without the qualifiers of what it points to, at every
/// level: `const char *const *` and `char **` are one element of an array.
static clang::QualType barePointer(clang::QualType type,
                                   const clang::ASTContext &ast) {
  type = type.getCanonicalType().getUnqualifiedType();
  return type->isPointerType() && !type->isFunctionPointerType()
             ? ast.getPointerType(barePointer(type->getPointeeType(), ast))
             : type;
}

std::uint64_t TypeLayouts::pointerIdentity(clang::QualType type) {
  return type->isPointerType() ? identityOf(type) : 0;
}

std::uint64_t TypeLayouts::identityOf(clang::QualType type) {
  type = barePointer(type, ast);
  const clang::Type *canonical =
      type.getCanonicalType().getUnqualifiedType().getTypePtr();
  if (const auto found = identities.find(canonical); found != identities.end())
    return found->second;
  const std::string name = keyOf(type);
  std::string text = name + '\0' + shape(type, 0);
  // A type declared in a function is named without it: its place tells two
  // such types of one name apart.
  if (const clang::RecordDecl *record = type->getAsRecordDecl();
      record != nullptr && record->getParentFunctionOrMethod() != nullptr)
    text += '\0' + record->getLocation().printToString(ast.getSourceManager());
  // (The upper half is the name's alone: a unit that does not define the type
  // knows that one.)
  const std::uint64_t identity =
      nameIdentity(name) | (llvm::xxh3_64bits(text) & 0xFFFFFFFFU);
  return identities[canonical] = identity != 0 ? identity : 1;
}

std::uint64_t TypeLayouts::nameIdentity(llvm::StringRef name) {
  return llvm::xxh3_64bits(name) << 32U;
}

std::string TypeLayouts::layoutOfName(clang::QualType type) {
  type = type.getCanonicalType().getUnqualifiedType();
  const std::string name = keyOf(type);
  // (No type is spelled so.)
  std::string key = name + " (named)";
  if (!unit.layouts.contains(key)) {
    SafeUnit::TypeLayout layout;
    layout.identity = nameIdentity(name);
    layout.size = 1;
    layout.display = type.getAsString(ast.getPrintingPolicy());
    layout.flags = 16U;
    unit.layouts[key] = std::move(layout);
  }
  return key;
}

/// `type` is of bytes that a class of the library keeps an object in:
/// `unsigned char[sizeof(T)]`, `std::aligned_storage_t<sizeof(T)>`.
static bool rawStorage(clang::QualType type, const clang::ASTContext &ast,
                       unsigned depth = 0) {
  if (const clang::ArrayType *array = ast.getAsArrayType(type))
    return byteType(array->getElementType());
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record != nullptr)
    record = record->getDefinition();
  return record != nullptr && depth < 4 &&
         ast.getSourceManager().isInSystemHeader(record->getLocation()) &&
         llvm::any_of(
             record->fields(),
             [&](const clang::FieldDecl *field) {
               return rawStorage(field->getType(), ast, depth + 1);
             });
}

/// RFC 0054 amendment 43: what a class of the library keeps in raw storage of
/// type `storage`: the first type its template (or the one it is in) names that
/// has that size. The value of a map's node, the object of `std::make_shared`.
static clang::QualType storedIn(const clang::RecordDecl &record,
                                clang::QualType storage,
                                const clang::ASTContext &ast) {
  if (!ast.getLangOpts().CPlusPlus ||
      !ast.getSourceManager().isInSystemHeader(record.getLocation()) ||
      !rawStorage(storage, ast))
    return {};
  for (const clang::DeclContext *of = &record; of != nullptr && of->isRecord();
       of = of->getParent()) {
    const auto *specialization =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(of);
    if (specialization == nullptr)
      continue;
    for (const clang::TemplateArgument &argument :
         specialization->getTemplateArgs().asArray())
      if (argument.getKind() == clang::TemplateArgument::Type)
        if (const clang::QualType type = argument.getAsType();
            type->isObjectType() && !type->isIncompleteType() &&
            ast.getTypeSizeInChars(type) == ast.getTypeSizeInChars(storage))
          return type.getCanonicalType().getUnqualifiedType();
  }
  return {};
}

/// Amendment 43: whether `field` is a member of a union that may hold another
/// of its members. In a class of the library a union of one object and nothing
/// else (`std::optional`'s, libc++'s nodes') is where that object is.
static bool sharesBytes(const clang::FieldDecl &field,
                        const clang::ASTContext &ast) {
  const clang::RecordDecl *record = field.getParent();
  return record->isUnion() &&
         (!ast.getLangOpts().CPlusPlus ||
          !ast.getSourceManager().isInSystemHeader(record->getLocation()) ||
          llvm::any_of(record->fields(), [&](const clang::FieldDecl *other) {
            const clang::QualType type = other->getType();
            const clang::CXXRecordDecl *klass = type->getAsCXXRecordDecl();
            return other != &field && !byteType(type) &&
                   (klass == nullptr || !klass->hasDefinition() ||
                    !klass->isEmpty());
          }));
}

void TypeLayouts::flatten(clang::QualType type, std::uint64_t offset,
                          std::uint32_t stride, std::uint32_t elements,
                          std::uint32_t flags, unsigned depth,
                          SafeUnit::TypeLayout &out) {
  const clang::RecordDecl *record = completeRecord(type);
  if (record == nullptr || depth > 16 || out.parts.size() > 4096)
    return;
  const clang::ASTRecordLayout &layout = ast.getASTRecordLayout(record);
  const auto add = [&](clang::QualType part, std::uint64_t at,
                       std::uint32_t partStride, std::uint32_t count,
                       std::uint32_t partFlags) {
    out.parts.push_back({.identity = identityOf(part),
                         .offset = static_cast<std::uint32_t>(at),
                         .stride = partStride,
                         .elements = count,
                         .flags = partFlags});
    flatten(part, at, partStride, count, partFlags, depth + 1, out);
  };
  if (const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(record))
    for (const clang::CXXBaseSpecifier &base : cxx->bases())
      if (const auto *decl = base.getType()->getAsCXXRecordDecl();
          decl != nullptr && !base.isVirtual())
        add(base.getType(),
            offset + static_cast<std::uint64_t>(
                         layout.getBaseClassOffset(decl).getQuantity()),
            stride, elements, flags);
  // Amendment 58: what follows one another in each element of an array member
  // is one part, with how many there are.
  const auto many = [](std::uint32_t count) {
    constexpr unsigned InnerShift = 8;
    return count > 1 ? std::min(count, 0xffffffU) << InnerShift : 0U;
  };
  // RFC 0056 §3: the type's own last member, when it is an array, is
  // marked: in a block larger than the type its elements run to the block's
  // end.
  const clang::FieldDecl *last = nullptr;
  if (depth == 0 && !record->isUnion())
    for (const clang::FieldDecl *field : record->fields())
      last = field;
  const std::size_t before = out.parts.size();
  for (const clang::FieldDecl *field : record->fields()) {
    if (field->isBitField())
      continue;
    const std::uint32_t inside = sharesBytes(*field, ast) ? 1 : 0;
    const std::uint64_t at = offset + (ast.getFieldOffset(field) / 8);
    const clang::QualType fieldType = field->getType();
    const std::size_t firstPart = out.parts.size();
    const auto trailing = [&] {
      if (field == last && fieldType->isArrayType() &&
          out.parts.size() > firstPart)
        out.parts[firstPart].flags |= 4U;
    };
    // A pointer or `bool` of the type's own bytes: no scalar view covers it.
    clang::QualType element = fieldType;
    if (const clang::QualType stored = storedIn(*record, fieldType, ast);
        !stored.isNull()) {
      if (stored->isAnyPointerType())
        out.parts.push_back({.identity = pointerIdentity(stored),
                             .offset = static_cast<std::uint32_t>(at),
                             .stride = stride,
                             .elements = elements,
                             .flags = flags | 2U});
      else
        add(stored, at, stride, elements, flags);
    }
    std::uint32_t count = 1;
    // RFC 0056 §3: a flexible array member is a part of no elements with
    // its element's stride: a block larger than its type holds the member's
    // elements from there to its end.
    if (const auto *flexible = ast.getAsIncompleteArrayType(fieldType)) {
      const clang::QualType each = flexible->getElementType();
      if (stride != 0 || each->isIncompleteType() || each->isDependentType())
        continue;
      const bool pointer = each->isAnyPointerType() || each->isBooleanType() ||
                           each->isMemberPointerType() ||
                           each->isBlockPointerType();
      out.parts.push_back(
          {.identity = pointer ? pointerIdentity(each) : identityOf(each),
           .offset = static_cast<std::uint32_t>(at),
           .stride = static_cast<std::uint32_t>(
               ast.getTypeSizeInChars(each).getQuantity()),
           .elements = 0,
           .flags = flags | inside | (pointer ? 2U : 0U) |
                    (each->isBooleanType() ? 16U : 0U)});
      trailing();
      continue;
    }
    // An array of arrays is its innermost elements, in order (amendment
    // 33: a row's pointer runs over the member's rows, as in the
    // member's own bytes).
    const clang::ConstantArrayType *array =
        ast.getAsConstantArrayType(fieldType);
    for (const clang::ConstantArrayType *dimension = array;
         dimension != nullptr;
         dimension = ast.getAsConstantArrayType(element)) {
      element = dimension->getElementType();
      count *= static_cast<std::uint32_t>(dimension->getZExtSize());
    }
    if (element->isAnyPointerType() || element->isReferenceType() ||
        element->isBooleanType() || element->isMemberPointerType() ||
        element->isBlockPointerType()) {
      const auto width = static_cast<std::uint32_t>(
          ast.getTypeSizeInChars(element).getQuantity());
      // RFC 0058 §8: a link (an owner, or a member of a library owner's
      // structure) is one the monitor does not ask for a mark.
      const bool link =
          llvm::any_of(field->specific_attrs<clang::AnnotateAttr>(),
                       [](const clang::AnnotateAttr *attribute) {
                         return attribute->getAnnotation() == LinkAnnotation;
                       }) ||
          hasAnnotation(annotationsOf(element, ast), OwnedAnnotation);
      const std::uint32_t pointerFlags = flags | inside | 2U |
                                         (link ? 8U : 0U) |
                                         (element->isBooleanType() ? 16U : 0U);
      if (stride == 0)
        // (An array of one, or of none, is an array: RFC 0056 §3's
        // trailing members.)
        out.parts.push_back({.identity = pointerIdentity(element),
                             .offset = static_cast<std::uint32_t>(at),
                             .stride = element != fieldType ? width : 0,
                             .elements = count,
                             .flags = pointerFlags});
      else
        out.parts.push_back({.identity = pointerIdentity(element),
                             .offset = static_cast<std::uint32_t>(at),
                             .stride = stride,
                             .elements = elements,
                             .flags = pointerFlags | many(count)});
      trailing();
      continue;
    }
    if (completeRecord(fieldType) != nullptr) {
      add(fieldType, at, stride, elements, flags | inside);
    } else if (array != nullptr && stride == 0 &&
               completeRecord(element) != nullptr) {
      add(element, at,
          static_cast<std::uint32_t>(
              ast.getTypeSizeInChars(element).getQuantity()),
          count, flags | inside);
    } else if (array != nullptr && completeRecord(element) != nullptr) {
      const auto width = static_cast<std::uint32_t>(
          ast.getTypeSizeInChars(element).getQuantity());
      out.parts.push_back({.identity = identityOf(element),
                           .offset = static_cast<std::uint32_t>(at),
                           .stride = stride,
                           .elements = elements,
                           .flags = flags | inside | many(count)});
      for (std::uint32_t i = 0; i < count && out.parts.size() <= 4096; ++i)
        flatten(element, at + (std::uint64_t{i} * width), stride, elements,
                flags | inside, depth + 1, out);
    } else if (array != nullptr && stride != 0 &&
               (element->isArithmeticType() || element->isEnumeralType())) {
      out.parts.push_back({.identity = identityOf(element),
                           .offset = static_cast<std::uint32_t>(at),
                           .stride = stride,
                           .elements = elements,
                           .flags = flags | inside | many(count)});
    } else if (array != nullptr &&
               (element->isArithmeticType() || element->isEnumeralType())) {
      // An array member of a scalar: a conversion to its element at one of
      // its elements runs to its last (amendment 22).
      out.parts.push_back({.identity = identityOf(element),
                           .offset = static_cast<std::uint32_t>(at),
                           .stride = static_cast<std::uint32_t>(
                               ast.getTypeSizeInChars(element).getQuantity()),
                           .elements = count,
                           .flags = flags | inside});
    } else if (out.parts.size() > before && inside == 0 &&
               (fieldType->isArithmeticType() || fieldType->isEnumeralType()) &&
               out.parts.back().identity == identityOf(fieldType)) {
      // RFC 0056 amendment 70: a number right after an array of its type is a
      // part, too: a pointer to it is not only that array's end.
      const SafeUnit::TypeLayout::Part &ahead = out.parts.back();
      const auto width = static_cast<std::uint64_t>(
          ast.getTypeSizeInChars(fieldType).getQuantity());
      const std::uint64_t length =
          stride == 0 ? ahead.elements : ahead.flags >> 8U;
      if (length > 1 && ahead.offset + (length * width) == at)
        out.parts.push_back({.identity = ahead.identity,
                             .offset = static_cast<std::uint32_t>(at),
                             .stride = stride,
                             .elements = elements,
                             .flags = flags});
    }
    trailing();
  }
}

std::string TypeLayouts::layoutOfBytes(bool written) {
  // (No type is spelled so.)
  std::string key = written ? "void (written)" : "void (read)";
  if (!unit.layouts.contains(key)) {
    SafeUnit::TypeLayout layout;
    layout.identity = llvm::xxh3_64bits(key);
    layout.size = 1;
    layout.display = "void";
    layout.flags = 1U | 2U | (written ? 8U : 4U);
    unit.layouts[key] = std::move(layout);
  }
  return key;
}

/// RFC 0068 §1: an object of `type` is of an aliased class, or has one in its
/// bytes: as a base, a member, an element, or in the raw storage of a class of
/// the library, whose arguments then name it (a list's node, the block of a
/// `std::make_shared`). In C (amendment 1): of such a struct, or has one in it.
bool holdsAliased(clang::QualType type, const clang::ASTContext &ast,
                  unsigned depth) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  if (!ast.getLangOpts().CPlusPlus) {
    const clang::RecordDecl *plain = type->getAsRecordDecl();
    return plain != nullptr && depth <= 16 &&
           (llvm::any_of(plain->redecls(),
                         [](const clang::TagDecl *each) {
                           return hasAnnotateAttr(*each, AliasedAnnotation);
                         }) ||
            (plain->getDefinition() != nullptr &&
             llvm::any_of(plain->getDefinition()->fields(),
                          [&](const clang::FieldDecl *field) {
                            return holdsAliased(field->getType(), ast,
                                                depth + 1);
                          })));
  }
  const clang::CXXRecordDecl *record =
      type->isReferenceType() ? nullptr : type->getAsCXXRecordDecl();
  if (record != nullptr)
    record = record->getDefinition();
  if (record == nullptr || depth > 16)
    return false;
  if (llvm::any_of(record->specific_attrs<clang::AnnotateAttr>(),
                   [](const clang::AnnotateAttr *each) {
                     return each->getAnnotation() == AliasedAnnotation;
                   }) ||
      llvm::any_of(record->bases(), [&](const clang::CXXBaseSpecifier &base) {
        return holdsAliased(base.getType(), ast, depth + 1);
      }))
    return true;
  const auto named = [&](const clang::DeclContext *of) {
    const auto *specialization =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(of);
    return specialization != nullptr &&
           llvm::any_of(
               specialization->getTemplateArgs().asArray(),
               [&](const clang::TemplateArgument &argument) {
                 return argument.getKind() == clang::TemplateArgument::Type &&
                        holdsAliased(argument.getAsType(), ast, depth + 1);
               });
  };
  return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
    if (!rawStorage(field->getType(), ast))
      return holdsAliased(field->getType(), ast, depth + 1);
    return ast.getSourceManager().isInSystemHeader(record->getLocation()) &&
           (named(record) || named(record->getDeclContext()));
  });
}

bool refersToAliased(clang::QualType type, const clang::ASTContext &ast) {
  return !type.isNull() && type->isPointerType() &&
         holdsAliased(type->getPointeeType(), ast);
}

std::string TypeLayouts::layoutOf(clang::QualType type) {
  type = type.getCanonicalType().getUnqualifiedType();
  // An array's layout is its element's: a block holds an array of its type.
  while (const auto *array = ast.getAsArrayType(type))
    type = array->getElementType().getCanonicalType().getUnqualifiedType();
  if (type->isVoidType() || type->isIncompleteType() ||
      type->isDependentType() || type->isFunctionType())
    return {};
  std::string key = keyOf(type);
  if (unit.layouts.contains(key))
    return key;
  SafeUnit::TypeLayout layout;
  layout.identity = identityOf(type);
  layout.size =
      static_cast<std::uint64_t>(ast.getTypeSizeInChars(type).getQuantity());
  layout.display = type.getAsString(ast.getPrintingPolicy());
  if (holdsAliased(type, ast))
    layout.holds = TypeSet::All;
  else if (const TypeSet held = blockTypes(type, ast); held.below == 0)
    layout.holds = held.bits & ~TypeSet::HoldsAliased;
  if (!notPlain(type))
    layout.flags |= 1U;
  if (const clang::RecordDecl *record = completeRecord(type); record == nullptr)
    layout.flags |= 2U;
  else if (ast.getSourceManager().isInSystemHeader(record->getLocation()))
    layout.flags |= 32U;
  flatten(type, 0, 0, 1, 0, 0, layout);
  llvm::stable_sort(layout.parts, [](const auto &a, const auto &b) {
    return a.offset < b.offset;
  });
  unit.layouts[key] = std::move(layout);
  return key;
}

void TypeLayouts::site(const clang::CXXNewExpr &expression) {
  const std::string key = layoutOf(expression.getAllocatedType());
  if (!key.empty() && expression.isArray() &&
      (expression.doesUsualArrayDeleteWantSize() ||
       expression.getAllocatedType().isDestructedType()))
    unit.cookieTypes.insert(key);
}

void TypeLayouts::site(const clang::CastExpr &cast) {
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(
          cast.getSubExpr()->IgnoreParenImpCasts());
      call != nullptr && allocationCall(*call)) {
    const clang::QualType type =
        clang::infer_alloc::inferPossibleType(call, ast, &cast);
    if (!type.isNull())
      (void)layoutOf(type);
  }
}

void TypeLayouts::site(const clang::CallExpr &call) {
  if (const clang::FunctionDecl *callee = call.getDirectCallee();
      callee != nullptr && callee->getIdentifier() != nullptr &&
      callee->isExternC())
    if (const std::optional<core::LibraryMatch> row =
            core::LibrarySpec::shipped().lookup(callee->getName(),
                                                call.getNumArgs());
        row && row->entry != nullptr &&
        (row->entry->typedFlags & core::LibraryEntry::CharBlocks) != 0)
      (void)layoutOf(ast.CharTy);
  if (allocationCall(call)) {
    const clang::QualType type =
        clang::infer_alloc::inferPossibleType(&call, ast, nullptr);
    if (!type.isNull())
      (void)layoutOf(type);
  }
}

void TypeLayouts::site(const clang::VarDecl &variable) {
  // A local placed on the heap (RFC 0048 §5.1) is named by its mark.
  for (const auto *attribute : variable.specific_attrs<clang::AnnotateAttr>())
    if (attribute->getAnnotation().starts_with(PlacedAnnotation)) {
      const std::string key = layoutOf(variable.getType());
      const std::string printed = attribute->getAnnotation()
                                      .drop_front(PlacedAnnotation.size())
                                      .trim()
                                      .str();
      if (!key.empty() && !printed.empty() && printed != key &&
          !unit.layouts.contains(printed))
        unit.layouts[printed] = unit.layouts[key];
    }
  if (!variable.hasGlobalStorage() || variable.isStaticDataMember() ||
      variable.getType()->isDependentType() ||
      variable.getType()->isReferenceType() ||
      !variable.isThisDeclarationADefinition())
    return;
  const std::string key = layoutOf(variable.getType());
  if (key.empty())
    return;
  const std::string symbol = symbolOf(variable);
  if (!symbol.empty())
    unit.globalTypes[symbol] = key;
}

void TypeLayouts::collect(clang::TranslationUnitDecl &unitDecl) {
  struct Sites final : CodeVisitor<Sites> {
    TypeLayouts *self = nullptr;
    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
    [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
      return true;
    }
    bool VisitCXXNewExpr(clang::CXXNewExpr *expression) {
      self->site(*expression);
      return true;
    }
    bool VisitCastExpr(clang::CastExpr *cast) {
      self->site(*cast);
      return true;
    }
    bool VisitCallExpr(clang::CallExpr *call) {
      self->site(*call);
      return true;
    }
    bool VisitVarDecl(clang::VarDecl *variable) {
      self->site(*variable);
      return true;
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  } sites;
  sites.self = this;
  sites.TraverseDecl(&unitDecl);
  for (const clang::QualType type : allocated)
    (void)layoutOf(type);
}

std::string TypeLayouts::symbolOf(const clang::VarDecl &variable) {
  if (!mangler)
    mangler.reset(ast.createMangleContext());
  // A C function's static local is named `<function>.<local>`.
  if (!ast.getLangOpts().CPlusPlus && variable.isStaticLocal()) {
    const auto *function =
        llvm::dyn_cast<clang::FunctionDecl>(variable.getDeclContext());
    return function != nullptr
               ? function->getName().str() + "." + variable.getName().str()
               : std::string();
  }
  if (!mangler->shouldMangleDeclName(&variable))
    return variable.getName().str();
  std::string name;
  llvm::raw_string_ostream text(name);
  mangler->mangleName(clang::GlobalDecl(&variable), text);
  return name;
}

std::string TypeLayouts::typeInformation(clang::QualType type) {
  if (!mangler)
    mangler.reset(ast.createMangleContext());
  std::string name;
  llvm::raw_string_ostream text(name);
  mangler->mangleCXXRTTI(type.getCanonicalType().getUnqualifiedType(), text);
  return name;
}

//===-- The marks (§2.3)
//---------------------------------------------------===//

TypeMarks::TypeMarks(clang::ASTContext &ast, SafeUnit &unit)
    : ast(ast), unit(unit), layouts(ast, unit), places(ast, unit) {}

TypeMarks::~TypeMarks() = default;

clang::FunctionDecl *TypeMarks::marker(llvm::StringRef name) {
  clang::FunctionDecl *&declared = markers[name];
  if (declared != nullptr)
    return declared;
  const clang::QualType pointer = ast.VoidPtrTy;
  clang::FunctionProtoType::ExtProtoInfo info;
  info.ExceptionSpec.Type = clang::EST_BasicNoexcept;
  llvm::SmallVector<clang::QualType, 3> types = {pointer, ast.LongTy};
  if (name == UnlinksMarker)
    types.push_back(pointer);
  const clang::QualType type = ast.getFunctionType(pointer, types, info);
  clang::TranslationUnitDecl *unitDecl = ast.getTranslationUnitDecl();
  declared = clang::FunctionDecl::Create(
      ast, unitDecl, {}, {},
      clang::DeclarationName(&ast.Idents.get(
          (llvm::Twine("__weavec_marker_") + name.drop_front(9)).str())),
      type, ast.getTrivialTypeSourceInfo(type), clang::SC_Extern);
  llvm::SmallVector<clang::ParmVarDecl *, 3> parameters;
  for (const clang::QualType each : types)
    parameters.push_back(clang::ParmVarDecl::Create(
        ast, declared, {}, {}, nullptr, each,
        ast.getTrivialTypeSourceInfo(each), clang::SC_None, nullptr));
  declared->setParams(parameters);
  declared->addAttr(clang::AsmLabelAttr::CreateImplicit(ast, name));
  declared->addAttr(clang::NoThrowAttr::CreateImplicit(ast));
  declared->setImplicit();
  return declared;
}

/// `marker((void *)pointer, index)`, of the pointer's own type.
clang::Expr *TypeMarks::call(llvm::StringRef name, clang::Expr *pointer,
                             std::uint64_t index, clang::SourceLocation at,
                             clang::Expr *place) {
  clang::FunctionDecl *function = marker(name);
  auto *reference = clang::DeclRefExpr::Create(
      ast, clang::NestedNameSpecifierLoc(), {}, function, false, at,
      function->getType(), clang::VK_LValue);
  auto *callee = clang::ImplicitCastExpr::Create(
      ast, ast.getPointerType(function->getType()),
      clang::CK_FunctionToPointerDecay, reference, nullptr, clang::VK_PRValue,
      clang::FPOptionsOverride());
  auto *argument = clang::ImplicitCastExpr::Create(
      ast, ast.VoidPtrTy, clang::CK_BitCast, pointer, nullptr,
      clang::VK_PRValue, clang::FPOptionsOverride());
  auto *count = clang::IntegerLiteral::Create(
      ast,
      llvm::APInt(static_cast<unsigned>(ast.getTypeSize(ast.LongTy)), index),
      ast.LongTy, at);
  llvm::SmallVector<clang::Expr *, 3> arguments = {argument, count};
  if (place != nullptr) {
    auto *address = clang::UnaryOperator::Create(
        ast, place, clang::UO_AddrOf, ast.getPointerType(place->getType()),
        clang::VK_PRValue, clang::OK_Ordinary, at, false,
        clang::FPOptionsOverride());
    arguments.push_back(clang::ImplicitCastExpr::Create(
        ast, ast.VoidPtrTy, clang::CK_BitCast, address, nullptr,
        clang::VK_PRValue, clang::FPOptionsOverride()));
    rewritten.insert(address);
    rewritten.insert(arguments.back());
  }
  auto *made = clang::CallExpr::Create(ast, callee, arguments, ast.VoidPtrTy,
                                       clang::VK_PRValue, at,
                                       clang::FPOptionsOverride());
  auto *back = clang::ImplicitCastExpr::Create(
      ast, pointer->getType(), clang::CK_BitCast, made, nullptr,
      clang::VK_PRValue, clang::FPOptionsOverride());
  // (The marks' own conversions are not the program's.)
  rewritten.insert(argument);
  rewritten.insert(made);
  rewritten.insert(back);
  return back;
}

/// The marked form of `expression`: a pointer, or an lvalue (through its
/// address).
clang::Expr *TypeMarks::wrap(llvm::StringRef name, clang::Expr *expression,
                             std::uint64_t index) {
  const clang::SourceLocation at = expression->getExprLoc();
  if (!expression->isGLValue())
    return call(name, expression, index, at);
  const clang::QualType type = expression->getType();
  auto *address = clang::UnaryOperator::Create(
      ast, expression, clang::UO_AddrOf, ast.getPointerType(type),
      clang::VK_PRValue, clang::OK_Ordinary, at, false,
      clang::FPOptionsOverride());
  rewritten.insert(address);
  return clang::UnaryOperator::Create(ast, call(name, address, index, at),
                                      clang::UO_Deref, type, clang::VK_LValue,
                                      clang::OK_Ordinary, at, false,
                                      clang::FPOptionsOverride());
}

void TypeMarks::Rewrite::apply() const {
  if (slot != nullptr)
    *slot = replacement;
  else if (auto *cast = llvm::dyn_cast<clang::CastExpr>(node))
    cast->setSubExpr(replacement);
  else if (auto *member = llvm::dyn_cast<clang::MemberExpr>(node))
    member->setBase(replacement);
}

void TypeMarks::Rewrite::undo() const {
  if (slot != nullptr)
    *slot = original;
  else if (auto *cast = llvm::dyn_cast<clang::CastExpr>(node))
    cast->setSubExpr(original);
  else if (auto *member = llvm::dyn_cast<clang::MemberExpr>(node))
    member->setBase(original);
}

/// The text of `expression` as the program wrote it, when it is short; a
/// variable's or a member's name otherwise.
static std::string arrivalText(const clang::Expr &expression,
                               const clang::ASTContext &ast) {
  const llvm::StringRef spelled = sourceText(
      clang::CharSourceRange::getTokenRange(expression.getSourceRange()),
      ast.getSourceManager(), ast.getLangOpts());
  if (!spelled.empty() && spelled.size() <= 48 && !spelled.contains('\n'))
    return spelled.str();
  const clang::Expr *inner = expression.IgnoreParenImpCasts();
  if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(inner))
    return reference->getDecl()->getNameAsString();
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(inner))
    return member->getMemberDecl()->getNameAsString();
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(inner);
      call != nullptr && call->getDirectCallee() != nullptr)
    return call->getDirectCallee()->getNameAsString() + "()";
  return "the pointer";
}

/// Where the declaration `expression` reads a pointer from is (a
/// parameter, a member, a global, a function for its result), as the list
/// of found bounds names it (RFC 0056 §8); empty for any other.
static std::string arrivalDeclared(const clang::Expr &expression,
                                   const clang::ASTContext &ast) {
  const clang::Expr *inner = expression.IgnoreParenImpCasts();
  const clang::Decl *from = nullptr;
  if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(inner)) {
    if (const auto *variable =
            llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
        variable != nullptr && (llvm::isa<clang::ParmVarDecl>(variable) ||
                                !variable->hasLocalStorage()))
      from = variable;
  } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(inner)) {
    from = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(inner)) {
    from = call->getDirectCallee();
  }
  if (from == nullptr)
    return "";
  return FixPlanner::placeOf(*from, ast.getSourceManager()).text();
}

std::optional<std::uint64_t> TypeMarks::arrivalOf(clang::QualType type,
                                                  const clang::Expr &origin,
                                                  VoidAccess bytes) {
  const std::string layout =
      bytes != VoidAccess::None
          ? layouts.layoutOfBytes(bytes == VoidAccess::Write)
          : layouts.layoutOf(type);
  if (layout.empty())
    return std::nullopt;
  const std::string text = arrivalText(origin, ast);
  const std::string declared = arrivalDeclared(origin, ast);
  const bool anywhere = bytes == VoidAccess::None && type->isRecordType() &&
                        origin.getType()->isPointerType() &&
                        places.mayEnd(origin);
  // (Amendment 75: a checked unit's code is made before that is known.)
  const std::uint64_t member =
      bytes == VoidAccess::None && type->isRecordType() && !unit.fast
          ? positionMember(*origin.IgnoreParenImpCasts()).value_or(0)
          : 0;
  const auto [entry, added] = arrivalIndex.try_emplace(
      layout + '\0' + text + '\0' + declared + (anywhere ? "\1" : ""),
      static_cast<std::uint64_t>(unit.arrivals.size()));
  if (added && (anywhere || member != 0))
    unsaid.emplace_back(entry->second, type);
  if (added)
    unit.arrivals.push_back(
        {.layout = layout,
         .text = text,
         .declared = declared,
         .position = bytes == VoidAccess::None && isPositionType(type),
         .unsaid = anywhere,
         .member = member});
  return entry->second;
}

clang::Expr *TypeMarks::arrivalMark(clang::Expr *value, clang::QualType type,
                                    const clang::Expr &origin,
                                    VoidAccess bytes) {
  const std::optional<std::uint64_t> index = arrivalOf(type, origin, bytes);
  return index ? call(ArrivalMarker, value, *index, origin.getExprLoc())
               : nullptr;
}

void TypeMarks::arrive(clang::Stmt **slot, clang::QualType type,
                       VoidAccess bytes) {
  auto *expression = llvm::cast<clang::Expr>(*slot);
  if (!arrived.insert(expression).second)
    return;
  clang::Expr *arrival = arrivalMark(expression, type, *expression, bytes);
  if (arrival == nullptr)
    return;
  // (C has no function the compiler evaluates.)
  if (ast.getLangOpts().CPlusPlus)
    arrival = unlessConstant(expression, arrival);
  rewrites.push_back({.node = nullptr,
                      .original = expression,
                      .replacement = arrival,
                      .slot = slot});
  rewrites.back().apply();
}

std::optional<std::uint64_t>
TypeMarks::positionMember(const clang::Expr &place) {
  const auto *member = llvm::dyn_cast<clang::MemberExpr>(place.IgnoreParens());
  return positionField(member != nullptr ? llvm::dyn_cast<clang::FieldDecl>(
                                               member->getMemberDecl())
                                         : nullptr);
}

std::optional<std::uint64_t>
TypeMarks::positionField(const clang::FieldDecl *field) {
  if (field == nullptr || !ast.getLangOpts().CPlusPlus ||
      !field->getType()->isPointerType())
    return std::nullopt;
  // (A fast unit's marks are made once all of it was read.)
  if (unit.fast)
    return isPositionMember(*field, unit, ast) ? std::optional<std::uint64_t>(0)
                                               : std::nullopt;
  const auto [at, added] = storedIndex.try_emplace(field, storedIndex.size());
  if (added)
    unit.storedMembers.push_back(field);
  return at->second + 1;
}

void TypeMarks::position(clang::Stmt **slot, std::uint64_t member) {
  auto *expression = llvm::cast<clang::Expr>(*slot);
  rewrites.push_back({.node = nullptr,
                      .original = expression,
                      .replacement = call(PositionMarker, expression, member,
                                          expression->getExprLoc()),
                      .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::step(clang::Stmt **slot) {
  auto *expression = llvm::cast<clang::Expr>(*slot);
  const clang::Expr *inner = expression->IgnoreParens();
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(inner);
  const auto *compound = llvm::dyn_cast<clang::CompoundAssignOperator>(inner);
  clang::Expr *place = unary != nullptr ? unary->getSubExpr()
                                        : compound->getLHS()->IgnoreParens();
  const clang::QualType type = place->getType().getUnqualifiedType();
  const clang::SourceLocation at = inner->getExprLoc();
  // The place is evaluated once, and the value read from it.
  // (The AST's context owns its nodes: one made and not used is no leak.)
  // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
  auto *where = new (ast) clang::OpaqueValueExpr(
      at, place->getType(), clang::VK_LValue, place->getObjectKind(), place);
  auto *read = clang::ImplicitCastExpr::Create(
      ast, type, clang::CK_LValueToRValue, where, nullptr, clang::VK_PRValue,
      clang::FPOptionsOverride());
  arrived.insert(read);
  clang::Expr *arrival = arrivalMark(read, type->getPointeeType(), *place);
  if (arrival == nullptr)
    return;
  // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
  auto *old = new (ast) clang::OpaqueValueExpr(at, type, clang::VK_PRValue,
                                               clang::OK_Ordinary, arrival);
  const bool down = unary != nullptr
                        ? unary->isDecrementOp()
                        : compound->getOpcode() == clang::BO_SubAssign;
  clang::Expr *by =
      unary != nullptr
          ? clang::IntegerLiteral::Create(
                ast,
                llvm::APInt(static_cast<unsigned>(ast.getTypeSize(ast.IntTy)),
                            1),
                ast.IntTy, at)
          : compound->getRHS();
  clang::Expr *moved = clang::BinaryOperator::Create(
      ast, old, by, down ? clang::BO_Sub : clang::BO_Add, type,
      clang::VK_PRValue, clang::OK_Ordinary, at, clang::FPOptionsOverride());
  if (isPositionType(type->getPointeeType()))
    moved = call(PositionMarker, moved, 0, at);
  else if (const std::optional<std::uint64_t> member = positionMember(*place))
    moved = call(PositionMarker, moved, *member, at);
  const bool cxx = ast.getLangOpts().CPlusPlus;
  auto *stored = clang::BinaryOperator::Create(
      ast, where, moved, clang::BO_Assign, type,
      cxx ? clang::VK_LValue : clang::VK_PRValue, clang::OK_Ordinary, at,
      clang::FPOptionsOverride());
  const std::array<clang::Expr *, 3> steps{where, old, stored};
  auto *whole = clang::PseudoObjectExpr::Create(
      ast, expression, steps, unary != nullptr && unary->isPostfix() ? 1 : 2);
  arrived.insert(old);
  rewrites.push_back(
      {.node = nullptr,
       .original = expression,
       .replacement = cxx ? unlessConstant(expression, whole) : whole,
       .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::refer(clang::Expr &place) {
  auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(&place);
  clang::Stmt **slot = &*place.child_begin();
  auto *pointer = llvm::cast<clang::Expr>(*slot);
  const clang::QualType type = subscript != nullptr
                                   ? place.getType()
                                   : pointer->getType()->getPointeeType();
  const clang::SourceLocation at = place.getExprLoc();
  if (type.isNull() || type->isDependentType() || type->isFunctionType() ||
      type->isIncompleteType() || type->isSizelessType())
    return;
  // (The AST's context owns its nodes.)
  // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
  if (subscript != nullptr) {
    // `a[i]` is made `(&a[i])[0]`.
    auto *element = new (ast) clang::ArraySubscriptExpr(
        subscript->getLHS(), subscript->getRHS(), place.getType(),
        place.getValueKind(), place.getObjectKind(),
        subscript->getRBracketLoc());
    pointer = clang::UnaryOperator::Create(
        ast, element, clang::UO_AddrOf, ast.getPointerType(place.getType()),
        clang::VK_PRValue, clang::OK_Ordinary, at, false,
        clang::FPOptionsOverride());
    rewritten.insert(element);
    rewritten.insert(pointer);
  }
  clang::Expr *address = unlessConstant(
      pointer, call(RefersMarker, pointer,
                    static_cast<std::uint64_t>(
                        ast.getTypeSizeInChars(type).getQuantity()),
                    at));
  const auto rewrite = [&](clang::Stmt **where, clang::Expr *by) {
    rewrites.push_back({.node = nullptr,
                        .original = llvm::cast<clang::Expr>(*where),
                        .replacement = by,
                        .slot = where});
    rewrites.back().apply();
  };
  rewrite(slot, address);
  if (subscript != nullptr)
    rewrite(&*std::next(place.child_begin()),
            clang::IntegerLiteral::Create(
                ast,
                llvm::APInt::getZero(static_cast<unsigned>(
                    ast.getTypeSize(ast.getPointerDiffType()))),
                ast.getPointerDiffType(), at));
  // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)
}

void TypeMarks::holds(clang::Stmt **slot) {
  auto *kept = llvm::cast<clang::Expr>(*slot);
  const clang::QualType object = kept->getType()->getPointeeType();
  const clang::SourceLocation at = kept->getExprLoc();
  const auto bytes =
      static_cast<std::uint64_t>(ast.getTypeSizeInChars(object).getQuantity());
  clang::Expr *replacement = nullptr;
  if (kept->isPRValue()) {
    replacement = unlessConstant(kept, call(HoldsMarker, kept, bytes, at));
  } else {
    // `place` is made `*compared(&place)`.
    const std::uint64_t index = arrivalOf(object, *kept).value_or(UINT32_MAX);
    clang::Expr *address = clang::UnaryOperator::Create(
        ast, kept, clang::UO_AddrOf, ast.getPointerType(kept->getType()),
        clang::VK_PRValue, clang::OK_Ordinary, at, false,
        clang::FPOptionsOverride());
    rewritten.insert(address);
    replacement = clang::UnaryOperator::Create(
        ast,
        unlessConstant(address,
                       call(PlaceMarker, address, bytes << 32U | index, at)),
        clang::UO_Deref, kept->getType(), kept->getValueKind(),
        kept->getObjectKind(), at, false, clang::FPOptionsOverride());
    rewritten.insert(replacement);
  }
  rewrites.push_back({.node = nullptr,
                      .original = kept,
                      .replacement = replacement,
                      .slot = slot});
  rewrites.back().apply();
}

/// The member function that gives the array whose element `call`, `a[i]`, is
/// (the table's `elements`), and the classes from the object's to its own.
static const clang::CXXMethodDecl *
arrayOf(const clang::CXXOperatorCallExpr &call,
        llvm::SmallVectorImpl<const clang::CXXBaseSpecifier *> &path) {
  if (call.getOperator() != clang::OO_Subscript || call.getNumArgs() != 2)
    return nullptr;
  const core::LibrarySpec &table = core::LibrarySpec::shipped();
  const clang::CXXRecordDecl *record =
      call.getArg(0)->IgnoreParenImpCasts()->getType()->getAsCXXRecordDecl();
  if (record == nullptr || !isLibrary(*record) || !record->hasDefinition())
    return nullptr;
  const std::string name = CxxKinds::qualifiedName(*record);
  const auto find = [&](const clang::CXXRecordDecl &in,
                        const auto &self) -> const clang::CXXMethodDecl * {
    for (const clang::CXXMethodDecl *method : in.methods())
      if (method->getDeclName().isIdentifier() && method->isConst() &&
          method->getNumParams() == 0 &&
          (method->isDefined() ||
           method->getTemplateInstantiationPattern() != nullptr) &&
          table.classMember(name, "elements", method->getNameAsString()))
        return method;
    for (const clang::CXXBaseSpecifier &base : in.bases())
      if (const clang::CXXRecordDecl *of = base.getType()->getAsCXXRecordDecl();
          of != nullptr && of->hasDefinition() && !base.isVirtual()) {
        path.push_back(&base);
        if (const clang::CXXMethodDecl *found =
                self(*of->getDefinition(), self))
          return found;
        path.pop_back();
      }
    return nullptr;
  };
  const clang::CXXMethodDecl *found = find(*record->getDefinition(), find);
  return found != nullptr && found->getReturnType()->isPointerType() &&
                 found->getReturnType()
                         ->getPointeeType()
                         .getCanonicalType()
                         .getUnqualifiedType() ==
                     call.getType().getCanonicalType().getUnqualifiedType()
             ? found
             : nullptr;
}

clang::ArraySubscriptExpr *TypeMarks::element(clang::Stmt **slot) {
  auto *call = llvm::dyn_cast<clang::CXXOperatorCallExpr>(*slot);
  llvm::SmallVector<const clang::CXXBaseSpecifier *, 2> bases;
  const clang::CXXMethodDecl *get = call != nullptr && !rewritten.contains(call)
                                        ? arrayOf(*call, bases)
                                        : nullptr;
  if (get == nullptr || !call->getArg(1)->getType()->isIntegerType())
    return nullptr;
  const clang::SourceLocation at = call->getExprLoc();
  // The argument as it was written: `operator[]` may be a base's.
  clang::Expr *object = call->getArg(0)->IgnoreParenImpCasts();
  if (!bases.empty()) {
    clang::CXXCastPath path;
    // The path is of the AST, which nothing here changes.
    for (const clang::CXXBaseSpecifier *base : bases)
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      path.push_back(const_cast<clang::CXXBaseSpecifier *>(base));
    object = clang::ImplicitCastExpr::Create(
        ast, bases.back()->getType(), clang::CK_UncheckedDerivedToBase, object,
        &path, object->getValueKind(), clang::FPOptionsOverride());
    rewritten.insert(object);
  }
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
  auto *method = const_cast<clang::CXXMethodDecl *>(get);
  if (!get->isDefined()) {
    if (instantiate)
      instantiate(*method, at);
    if (!get->isDefined())
      return nullptr;
  }
  auto *member = clang::MemberExpr::CreateImplicit(
      ast, object, /*IsArrow=*/false, method, ast.BoundMemberTy,
      clang::VK_PRValue, clang::OK_Ordinary);
  auto *given = clang::CXXMemberCallExpr::Create(
      ast, member, {}, get->getReturnType(), clang::VK_PRValue, at,
      clang::FPOptionsOverride());
  rewritten.insert(member);
  rewritten.insert(given);
  arrived.insert(given);
  // (Of `std::shared_ptr<T[4]>`, the type says how many there are.)
  const auto *made = llvm::dyn_cast_or_null<
      clang::ClassTemplateSpecializationDecl>(
      call->getArg(0)->IgnoreParenImpCasts()->getType()->getAsCXXRecordDecl());
  const clang::ConstantArrayType *whole =
      made != nullptr && made->getTemplateArgs().size() != 0 &&
              made->getTemplateArgs()[0].getKind() ==
                  clang::TemplateArgument::Type
          ? ast.getAsConstantArrayType(made->getTemplateArgs()[0].getAsType())
          : nullptr;
  clang::Expr *arrival =
      whole != nullptr
          ? this->call(ExtentMarker, given,
                       static_cast<std::uint64_t>(
                           ast.getTypeSizeInChars(clang::QualType(whole, 0))
                               .getQuantity()),
                       at)
          : arrivalMark(given, call->getType(), *call->getArg(0),
                        VoidAccess::None);
  if (arrival == nullptr)
    return nullptr;
  // (The AST's context owns its nodes.)
  // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks)
  auto *element = new (ast) clang::ArraySubscriptExpr(
      unlessConstant(given, arrival), call->getArg(1), call->getType(),
      clang::VK_LValue, clang::OK_Ordinary, at);
  rewrites.push_back({.node = nullptr,
                      .original = call,
                      .replacement = element,
                      .slot = slot});
  rewrites.back().apply();
  return element;
}

void TypeMarks::extent(clang::Stmt **slot, std::uint64_t bytes) {
  auto *expression = llvm::cast<clang::Expr>(*slot);
  if (!arrived.insert(expression).second)
    return;
  clang::Expr *bounded =
      call(ExtentMarker, expression, bytes, expression->getExprLoc());
  if (ast.getLangOpts().CPlusPlus)
    bounded = unlessConstant(expression, bounded);
  rewrites.push_back({.node = nullptr,
                      .original = expression,
                      .replacement = bounded,
                      .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::moved(const clang::CallExpr &copy, clang::Stmt **slot) {
  auto *expression = llvm::cast<clang::Expr>(*slot);
  const std::uint64_t index = unit.movedElements.size();
  if (!arrived.insert(expression).second)
    return;
  copies.try_emplace(&copy, index);
  const clang::QualType to = expression->IgnoreParenImpCasts()->getType();
  const clang::QualType element =
      to->isPointerType() ? to->getPointeeType()
                          : ast.getAsArrayType(to)->getElementType();
  unit.movedElements.push_back(
      {.size = static_cast<std::uint64_t>(
           ast.getTypeSizeInChars(element).getQuantity())});
  rewrites.push_back({.node = nullptr,
                      .original = expression,
                      .replacement = call(MovedMarker, expression, index,
                                          expression->getExprLoc()),
                      .slot = slot});
  rewrites.back().apply();
}

/// Whether `place` is `a[i]`, or a part of it, or is reached from a local that
/// may be the address of one: `r->name`, `*r`.
static bool ofElement(const clang::Expr &place) {
  const clang::Expr *part = place.IgnoreParens();
  const clang::Expr *pointer = nullptr;
  while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(part)) {
    part = member->getBase()->IgnoreParens();
    if (member->isArrow()) {
      pointer = part;
      break;
    }
  }
  if (const auto *load = llvm::dyn_cast<clang::UnaryOperator>(part);
      pointer == nullptr && load != nullptr &&
      load->getOpcode() == clang::UO_Deref)
    pointer = load->getSubExpr();
  if (pointer == nullptr)
    return llvm::isa<clang::ArraySubscriptExpr>(part);
  const auto *reference =
      llvm::dyn_cast<clang::DeclRefExpr>(pointer->IgnoreParenImpCasts());
  const auto *local =
      reference == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  if (local == nullptr || !local->hasLocalStorage() ||
      llvm::isa<clang::ParmVarDecl>(local))
    return false;
  const auto *address = local->getInit() == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::UnaryOperator>(
                                  local->getInit()->IgnoreParenCasts());
  return local->getInit() == nullptr ||
         (address != nullptr && address->getOpcode() == clang::UO_AddrOf &&
          llvm::isa<clang::ArraySubscriptExpr>(
              address->getSubExpr()->IgnoreParens()));
}

void TypeMarks::starts(clang::MemberExpr &member) {
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(member.getMemberDecl());
  const std::uint64_t index = unit.startedLinks.size();
  // (`n` of `n->link.next`)
  clang::MemberExpr *node = nodeMember(member);
  if (field == nullptr || node == nullptr ||
      !links.try_emplace(&member, index).second)
    return;
  clang::Stmt **slot = &*node->child_begin();
  auto *expression = llvm::cast<clang::Expr>(*slot);
  // (`low->right`, as the program says it.)
  const clang::SourceManager &sources = ast.getSourceManager();
  bool invalid = member.getSourceRange().isInvalid() ||
                 member.getBeginLoc().isMacroID() ||
                 member.getEndLoc().isMacroID();
  const llvm::StringRef said =
      invalid ? llvm::StringRef()
              : sourceText(clang::CharSourceRange::getTokenRange(
                               member.getSourceRange()),
                           sources, ast.getLangOpts(), &invalid);
  const bool whole =
      !invalid && !said.empty() && said.size() <= 80 && !said.contains('\n');
  unit.startedLinks.push_back(
      {.member = (whole ? said : field->getName()).str(),
       .offset = linkIn(*field, ast).offset,
       .released = {}});
  rewrites.push_back({.node = nullptr,
                      .original = expression,
                      .replacement = call(StartsMarker, expression, index,
                                          member.getExprLoc()),
                      .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::startsSlot(clang::UnaryOperator &slot) {
  const std::uint64_t index = unit.startedLinks.size();
  if (!links.try_emplace(&slot, index).second)
    return;
  clang::Stmt **child = &*slot.child_begin();
  auto *expression = llvm::cast<clang::Expr>(*child);
  std::string text;
  llvm::raw_string_ostream stream(text);
  stream << '*';
  expression->IgnoreParenImpCasts()->printPretty(stream, nullptr,
                                                 ast.getPrintingPolicy());
  unit.startedLinks.push_back({.member = text, .offset = 0, .released = {}});
  rewrites.push_back(
      {.node = nullptr,
       .original = expression,
       .replacement = call(StartsMarker, expression, index, slot.getExprLoc()),
       .slot = child});
  rewrites.back().apply();
}

void TypeMarks::drops(clang::CallExpr &call) {
  const llvm::SmallVector<const clang::FieldDecl *, 2> released =
      linksReleased(call, ast);
  // RFC 0064 §2: the block of a struct that counts its owners.
  const std::optional<CountReleased> counted = countReleased(call, ast);
  if ((released.empty() && !counted) ||
      droppedLinks.contains(
          {&call, released.empty() ? counted->field : released.front()}))
    return;
  clang::Stmt **slot =
      &*std::next(call.child_begin(), 1 + (counted ? counted->argument : 0));
  auto *expression = llvm::cast<clang::Expr>(*slot);
  const std::string name =
      llvm::cast<clang::DeclRefExpr>(expression->IgnoreParenImpCasts())
          ->getDecl()
          ->getNameAsString();
  clang::Expr *compared = expression;
  // (`base.next`: a link of the struct that the released one begins with.)
  const auto named = [&](const clang::FieldDecl &link) {
    std::string path;
    const clang::RecordDecl *node =
        link.getType()->getPointeeType()->getAsRecordDecl();
    const clang::RecordDecl *record = expression->IgnoreParenImpCasts()
                                          ->getType()
                                          ->getPointeeType()
                                          ->getAsRecordDecl();
    while (record != nullptr && record->getDefinition() != nullptr &&
           record->getCanonicalDecl() != node->getCanonicalDecl()) {
      record = record->getDefinition();
      if (record->field_empty())
        break;
      path += record->field_begin()->getName();
      path += '.';
      record = record->field_begin()->getType()->getAsRecordDecl();
    }
    return path + linkIn(link, ast).name;
  };
  for (const clang::FieldDecl *field : released) {
    const std::uint64_t index = unit.startedLinks.size();
    droppedLinks.emplace(std::pair(&call, field), index);
    unit.startedLinks.push_back({.member = named(*field),
                                 .offset = linkIn(*field, ast).offset,
                                 .released = name});
    compared = this->call(StartsMarker, compared, index, call.getExprLoc());
  }
  if (counted) {
    const std::uint64_t index = unit.startedLinks.size();
    droppedLinks.emplace(std::pair(&call, counted->field), index);
    unit.startedLinks.push_back(
        {.member = counted->name,
         .offset = counted->offset,
         .released = name,
         .count = static_cast<unsigned>(
             ast.getTypeSizeInChars(counted->field->getType()).getQuantity())});
    compared = this->call(StartsMarker, compared, index, call.getExprLoc());
  }
  rewrites.push_back({.node = nullptr,
                      .original = expression,
                      .replacement = compared,
                      .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::compare(const clang::CallExpr &call,
                        const clang::FieldDecl &link) {
  if (const auto at = droppedLinks.find({&call, &link});
      at != droppedLinks.end())
    unit.startedLinks[at->second].compared = true;
}

void TypeMarks::compare(const SafeUnit::EitherLink &either) {
  const auto at = droppedLinks.find({either.call, either.link});
  if (at == droppedLinks.end())
    return;
  SafeUnit::StartedLink &link = unit.startedLinks[at->second];
  // (Compared always, or not yet.)
  if (link.compared && link.with.empty())
    return;
  link.compared = true;
  link.with.push_back(linkIn(*either.with, ast).offset);
}

void TypeMarks::compare(const clang::Expr &member) {
  if (const auto link = links.find(&member); link != links.end())
    unit.startedLinks[link->second].compared = true;
}

/// `while ((j = queue_pop(q)))` as `while ((j = queue_pop(q)) ? 1 : (mark(q),
/// 0))`.
void TypeMarks::drains(const Drain &drain, clang::Stmt *&slot,
                       std::string member) {
  const std::uint64_t index = unit.startedLinks.size();
  if (!links.try_emplace(drain.condition, index).second)
    return;
  unit.startedLinks.push_back(
      {.member = std::move(member),
       .offset = static_cast<std::uint64_t>(
           ast.toCharUnitsFromBits(
                  static_cast<std::int64_t>(ast.getFieldOffset(drain.field)))
               .getQuantity()),
       .released = {},
       .drained = true});
  const clang::SourceLocation at = drain.condition->getExprLoc();
  const clang::FPOptionsOverride options;
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): in the unit's AST
  auto *object = const_cast<clang::Expr *>(drain.object);
  if (!object->getType()->isPointerType())
    object = clang::UnaryOperator::Create(
        ast, object, clang::UO_AddrOf, ast.getPointerType(object->getType()),
        clang::VK_PRValue, clang::OK_Ordinary, at, false, options);
  const auto number = [&](unsigned value) {
    return clang::IntegerLiteral::Create(
        ast,
        llvm::APInt(static_cast<unsigned>(ast.getTypeSize(ast.IntTy)), value),
        ast.IntTy, at);
  };
  clang::Expr *compared = clang::BinaryOperator::Create(
      ast, call(StartsMarker, object, index, at), number(drain.ends ? 1 : 0),
      clang::BO_Comma, ast.IntTy, clang::VK_PRValue, clang::OK_Ordinary, at,
      options);
  clang::Expr *goesOn = number(drain.ends ? 0 : 1);
  auto *condition = llvm::cast<clang::Expr>(slot);
  auto *either = new (ast)
      clang::ConditionalOperator(condition, at, drain.ends ? compared : goesOn,
                                 at, drain.ends ? goesOn : compared, ast.IntTy,
                                 clang::VK_PRValue, clang::OK_Ordinary);
  rewritten.insert(either);
  rewrites.push_back({.node = nullptr,
                      .original = condition,
                      .replacement = either,
                      .slot = &slot});
  rewrites.back().apply();
}

void TypeMarks::before(clang::BinaryOperator &assign, clang::Expr &compared) {
  clang::Expr *value = assign.getRHS();
  auto *both = clang::BinaryOperator::Create(
      ast, &compared, value, clang::BO_Comma, value->getType(),
      clang::VK_PRValue, clang::OK_Ordinary, value->getExprLoc(),
      clang::FPOptionsOverride());
  rewritten.insert(&compared);
  rewritten.insert(both);
  rewrites.push_back({.node = nullptr,
                      .original = value,
                      .replacement = both,
                      .slot = &*std::next(assign.child_begin())});
  rewrites.back().apply();
}

void TypeMarks::startsList(clang::BinaryOperator &assign) {
  clang::Expr *place = assign.getLHS();
  const std::uint64_t index = unit.startedLinks.size();
  if (place->HasSideEffects(ast) || !links.try_emplace(&assign, index).second)
    return;
  std::string text;
  llvm::raw_string_ostream stream(text);
  place->IgnoreParens()->printPretty(stream, nullptr, ast.getPrintingPolicy());
  unit.startedLinks.push_back({.member = text, .offset = 0, .released = {}});
  const clang::SourceLocation at = assign.getRHS()->getExprLoc();
  auto *address = clang::UnaryOperator::Create(
      ast, place, clang::UO_AddrOf, ast.getPointerType(place->getType()),
      clang::VK_PRValue, clang::OK_Ordinary, at, false,
      clang::FPOptionsOverride());
  rewritten.insert(address);
  before(assign, *call(StartsMarker, address, index, at));
}

clang::Expr *TypeMarks::withoutMarks(clang::Expr &expression) const {
  clang::Expr *plain = expression.IgnoreParenImpCasts();
  while (auto *mark = llvm::dyn_cast<clang::CallExpr>(plain)) {
    if (llvm::none_of(markers, [&](const auto &marker) {
          return marker.getValue() == mark->getDirectCallee();
        }))
      break;
    plain = mark->getArg(0)->IgnoreParenCasts();
  }
  return plain;
}

clang::Expr *TypeMarks::linkAgain(const clang::MemberExpr &link) {
  // (`r->next`, or `r->in.next`.)
  llvm::SmallVector<const clang::MemberExpr *, 2> steps{&link};
  while (!steps.back()->isArrow()) {
    const auto *of = llvm::dyn_cast<clang::MemberExpr>(
        steps.back()->getBase()->IgnoreParens());
    if (of == nullptr)
      return nullptr;
    steps.push_back(of);
  }
  // (Marks may stand around `r` by now.)
  const auto *node = llvm::dyn_cast<clang::DeclRefExpr>(
      withoutMarks(*steps.back()->getBase()));
  if (node == nullptr)
    return nullptr;
  const clang::SourceLocation at = link.getExprLoc();
  auto *named = clang::DeclRefExpr::Create(
      ast, clang::NestedNameSpecifierLoc(), {},
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      const_cast<clang::ValueDecl *>(node->getDecl()), false, at,
      node->getType(), clang::VK_LValue);
  rewritten.insert(named);
  clang::Expr *made = loaded(*named);
  for (const clang::MemberExpr *step : llvm::reverse(steps)) {
    made = clang::MemberExpr::CreateImplicit(
        ast, made, step->isArrow(), step->getMemberDecl(), step->getType(),
        clang::VK_LValue, clang::OK_Ordinary);
    rewritten.insert(made);
  }
  return loaded(*made);
}

clang::Expr *TypeMarks::loaded(clang::Expr &place) {
  auto *value = clang::ImplicitCastExpr::Create(
      ast, place.getType().getUnqualifiedType(), clang::CK_LValueToRValue,
      &place, nullptr, clang::VK_PRValue, clang::FPOptionsOverride());
  rewritten.insert(value);
  return value;
}

clang::Expr *TypeMarks::orThere(clang::Expr &node, clang::Expr &link,
                                clang::Expr &place) {
  const clang::SourceLocation at = node.getExprLoc();
  const clang::QualType type = node.getType();
  auto *there = clang::BinaryOperator::Create(
      ast, &link, loaded(place), clang::BO_EQ, ast.IntTy, clang::VK_PRValue,
      clang::OK_Ordinary, at, clang::FPOptionsOverride());
  auto *other = new (ast)
      clang::ConditionalOperator(there, at, loaded(place), at, &node, type,
                                 clang::VK_PRValue, clang::OK_Ordinary);
  auto *either = new (ast) clang::ConditionalOperator(
      &node, at, &node, at, other, type, clang::VK_PRValue, clang::OK_Ordinary);
  for (const clang::Expr *made : {static_cast<const clang::Expr *>(there),
                                  static_cast<const clang::Expr *>(other),
                                  static_cast<const clang::Expr *>(either)})
    rewritten.insert(made);
  return either;
}

void TypeMarks::unlinks(clang::BinaryOperator &assign, clang::MemberExpr &link,
                        const clang::MemberExpr *instead) {
  if (assign.getLHS()->HasSideEffects(ast) ||
      !unlinked.try_emplace(&assign, unit.unlinked.size()).second)
    return;
  const auto written = [&](const clang::Expr &expression) {
    std::string text;
    llvm::raw_string_ostream stream(text);
    expression.printPretty(stream, nullptr, ast.getPrintingPolicy());
    return text.size() > 100 ? text.substr(0, 97) + "..." : text;
  };
  clang::Stmt **slot = &*link.child_begin();
  auto *expression = llvm::cast<clang::Expr>(*slot);
  const std::uint64_t index = unit.unlinked.size();
  // (An earlier statement's link, `next = n->next;`, may have marks already.)
  clang::Expr *plain = withoutMarks(*expression);
  unit.unlinked.push_back({.place = written(*assign.getLHS()->IgnoreParens()),
                           .node = written(*plain)});
  if (!llvm::isa<clang::MemberExpr>(assign.getRHS()->IgnoreParenCasts())) {
    // `next = n->next; … l->head = next;`: `l->head = (mark(n), next);`, and
    // `n->prev->next = NULL;` as well.
    auto *node = llvm::cast<clang::DeclRefExpr>(plain);
    const clang::SourceLocation at = assign.getRHS()->getExprLoc();
    auto *named = clang::DeclRefExpr::Create(
        ast, clang::NestedNameSpecifierLoc(), {}, node->getDecl(), false, at,
        node->getType(), clang::VK_LValue);
    auto *value = clang::ImplicitCastExpr::Create(
        ast, node->getType(), clang::CK_LValueToRValue, named, nullptr,
        clang::VK_PRValue, clang::FPOptionsOverride());
    clang::Expr *taken = value;
    // (`old ? old : r->next == *at ? *at : old`)
    if (clang::Expr *other = instead == nullptr ? nullptr : linkAgain(*instead))
      taken = orThere(*value, *other, *assign.getLHS());
    clang::Expr *compared =
        call(UnlinksMarker, taken, index, at, assign.getLHS());
    for (const clang::Expr *made : {static_cast<const clang::Expr *>(named),
                                    static_cast<const clang::Expr *>(value)})
      rewritten.insert(made);
    before(assign, *compared);
    return;
  }
  rewrites.push_back({.node = nullptr,
                      .original = expression,
                      .replacement = call(UnlinksMarker, expression, index,
                                          link.getExprLoc(), assign.getLHS()),
                      .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::child(clang::BinaryOperator &equality,
                      const Replacements::Child &child) {
  if (child.link->HasSideEffects(ast) || equality.HasSideEffects(ast) ||
      !unlinked.try_emplace(&equality, unit.unlinked.size()).second)
    return;
  const auto written = [&](const clang::Expr &expression) {
    std::string text;
    llvm::raw_string_ostream stream(text);
    expression.printPretty(stream, nullptr, ast.getPrintingPolicy());
    return text;
  };
  const std::uint64_t index = unit.unlinked.size();
  unit.unlinked.push_back(
      {.place = written(*child.link),
       .node = written(*child.named->IgnoreParenImpCasts())});
  // `y->up == (y->up == z ? mark(y, &z->right) : y, z)`.
  const clang::SourceLocation at = equality.getExprLoc();
  const clang::FPOptionsOverride options;
  auto *holds = clang::BinaryOperator::Create(
      ast, equality.getLHS(), equality.getRHS(), clang::BO_EQ,
      equality.getType(), clang::VK_PRValue, clang::OK_Ordinary, at, options);
  clang::Expr *compared =
      call(UnlinksMarker, child.named, index, at, child.link);
  // (`p->left == (p->left == n ? n : mark(n, &p->right), n)`, for the other.)
  auto *either = new (ast) clang::ConditionalOperator(
      holds, at, child.other ? child.named : compared, at,
      child.other ? compared : child.named, child.named->getType(),
      clang::VK_PRValue, clang::OK_Ordinary);
  for (const clang::Expr *made : {static_cast<const clang::Expr *>(holds),
                                  static_cast<const clang::Expr *>(compared)})
    rewritten.insert(made);
  before(equality, *either);
}

void TypeMarks::keeps(clang::CallExpr &call) {
  if (call.getDirectCallee() != nullptr)
    return;
  for (unsigned i = 0; i < call.getNumArgs(); ++i) {
    clang::Expr *argument = call.getArg(i);
    if (!argument->getType()->isPointerType() || !keptAt(call, i, ast) ||
        !arrived.insert(argument).second)
      continue;
    rewrites.push_back({.node = nullptr,
                        .original = argument,
                        .replacement = this->call(KeepsMarker, argument, 0,
                                                  argument->getExprLoc()),
                        .slot = &*std::next(call.child_begin(), i + 1)});
    rewrites.back().apply();
  }
}

void TypeMarks::gives(clang::BinaryOperator &assign) {
  if (!giving.try_emplace(&assign, unit.given.size()).second)
    return;
  clang::Expr *value = assign.getRHS();
  rewrites.push_back({.node = nullptr,
                      .original = value,
                      .replacement = call(GivenMarker, value, unit.given.size(),
                                          value->getExprLoc()),
                      .slot = &*std::next(assign.child_begin())});
  rewrites.back().apply();
  unit.given.push_back(0);
}

void TypeMarks::given(const clang::BinaryOperator &assign) {
  if (const auto at = giving.find(&assign); at != giving.end())
    unit.given[at->second] = 1;
}

void TypeMarks::takes(clang::Expr *value) {
  while (true) {
    value = value->IgnoreParens();
    if (const auto *either =
            llvm::dyn_cast<clang::ConditionalOperator>(value)) {
      takes(either->getTrueExpr());
      value = either->getFalseExpr();
      continue;
    }
    auto *cast = llvm::dyn_cast<clang::CastExpr>(value);
    if (cast == nullptr)
      return;
    clang::Expr *place = cast->getSubExpr();
    if (cast->getCastKind() != clang::CK_LValueToRValue) {
      value = place;
      continue;
    }
    const clang::QualType type = place->getType();
    if (seen(cast) || type.isVolatileQualified() || !ofElement(*place) ||
        !ownsWithin(type, ast) ||
        !taking.try_emplace(place->IgnoreParens(), unit.takenElements.size())
             .second)
      return;
    add(cast, place, wrap(TakenMarker, place, unit.takenElements.size()));
    takenReads.insert(cast);
    unit.takenElements.push_back(
        {.size = static_cast<std::uint64_t>(
             ast.getTypeSizeInChars(type).getQuantity()),
         .owners = {}});
    return;
  }
}

/// A node of a list or a tree, in which a link owns another one: amendment 257.
static bool linksOwned(clang::QualType pointer, const clang::ASTContext &ast) {
  const auto *record = pointer->getPointeeType()->getAsRecordDecl();
  return !ast.getLangOpts().CPlusPlus && record != nullptr &&
         record->getDefinition() != nullptr &&
         llvm::any_of(record->getDefinition()->fields(),
                      [&](const clang::FieldDecl *field) {
                        return ownerLink(*field, ast);
                      });
}

const clang::VarDecl *copiedWhole(const clang::CastExpr &load,
                                  const clang::ASTContext &ast) {
  const auto *star =
      llvm::dyn_cast<clang::UnaryOperator>(load.getSubExpr()->IgnoreParens());
  const auto *pointer = load.getCastKind() != clang::CK_LValueToRValue ||
                                star == nullptr ||
                                star->getOpcode() != clang::UO_Deref ||
                                !load.getType()->isRecordType() ||
                                !ownsWithin(load.getType(), ast)
                            ? nullptr
                            : llvm::dyn_cast<clang::DeclRefExpr>(
                                  star->getSubExpr()->IgnoreParenImpCasts());
  return pointer == nullptr
             ? nullptr
             : llvm::dyn_cast<clang::VarDecl>(pointer->getDecl());
}

void TypeMarks::copied(const clang::CastExpr &load) {
  if (const clang::VarDecl *from = copiedWhole(load, ast))
    copiedFrom.insert(from);
}

void TypeMarks::fills(clang::CallExpr &call) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const bool known = rowOf(call).entry != nullptr ||
                     llvm::any_of(markers, [&](const auto &marker) {
                       return callee != nullptr && marker.second == callee;
                     });
  const auto isCopied = [&](const clang::Expr *argument) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(argument->IgnoreParenImpCasts());
    return named != nullptr &&
           copiedFrom.contains(
               llvm::dyn_cast<clang::VarDecl>(named->getDecl()));
  };
  for (clang::Stmt *&child : llvm::drop_begin(call.children())) {
    auto *argument = llvm::cast<clang::Expr>(child);
    clang::QualType type = argument->getType()->getPointeeType();
    // (`xfree(b)`, which takes a `void *`: amendment 304.)
    if (!type.isNull() && type->isVoidType() && !known)
      type = argument->IgnoreParenImpCasts()->getType()->getPointeeType();
    // (`&job`, of a struct with owners: RFC 0043, amendment 211.)
    const auto *address =
        llvm::dyn_cast<clang::UnaryOperator>(argument->IgnoreParenImpCasts());
    if (type.isNull() || type.isVolatileQualified() ||
        type.isConstQualified() ||
        !(type->isPointerType() ||
          (type->isRecordType() &&
           ((address != nullptr && address->getOpcode() == clang::UO_AddrOf &&
             ownsWithin(type, ast)) ||
            isCopied(argument) ||
            (argument->getType()->isVoidPointerType()
                 ? ownsWithin(type, ast)
                 : linksOwned(argument->getType(), ast))))) ||
        type->isFunctionPointerType() ||
        argument->isNullPointerConstant(
            ast, clang::Expr::NPC_ValueDependentIsNotNull) ||
        !taking
             .try_emplace(argument->IgnoreParenImpCasts(),
                          unit.takenElements.size())
             .second)
      continue;
    rewrites.push_back({.node = nullptr,
                        .original = argument,
                        .replacement = this->call(TakenMarker, argument,
                                                  unit.takenElements.size(),
                                                  argument->getExprLoc()),
                        .slot = &child});
    rewrites.back().apply();
    unit.takenElements.push_back(
        {.size = static_cast<std::uint64_t>(
             ast.getTypeSizeInChars(type).getQuantity()),
         .owners = {}});
  }
}

void TypeMarks::taken(const SafeUnit::Takes &each) {
  const auto at = taking.find(each.element);
  assert(
      (at != taking.end() || each.element->getType().isVolatileQualified()) &&
      "what the rules say is cleared has a mark");
  if (at == taking.end())
    return;
  SafeUnit::TakenElement &known = unit.takenElements[at->second];
  known.taken = std::max(known.taken, each.how);
  if (each.offset && !llvm::is_contained(known.owners, *each.offset))
    known.owners.push_back(*each.offset);
  if (const auto store = giving.find(each.after); store != giving.end())
    known.after = store->second + 1;
}

void TypeMarks::kept(clang::Stmt **slot, std::uint64_t index) {
  auto *pointer = llvm::cast<clang::Expr>(*slot);
  rewrites.push_back(
      {.node = nullptr,
       .original = pointer,
       .replacement = call(ChangeMarker, pointer, index, pointer->getExprLoc()),
       .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::emptied(clang::Stmt **slot, const clang::Expr &place,
                        std::uint64_t index) {
  auto *call = llvm::cast<clang::Expr>(*slot);
  const clang::SourceLocation at = call->getExprLoc();
  auto *address = clang::UnaryOperator::Create(
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      ast, const_cast<clang::Expr *>(&place), clang::UO_AddrOf,
      ast.getPointerType(place.getType()), clang::VK_PRValue,
      clang::OK_Ordinary, at, false, clang::FPOptionsOverride());
  rewritten.insert(address);
  auto *made = clang::BinaryOperator::Create(
      ast, call, this->call(EmptyMarker, address, index, at), clang::BO_Comma,
      address->getType(), clang::VK_PRValue, clang::OK_Ordinary, at,
      clang::FPOptionsOverride());
  rewritten.insert(made);
  rewrites.push_back(
      {.node = nullptr, .original = call, .replacement = made, .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::globals(clang::Stmt &statement) {
  if (llvm::isa<clang::UnaryExprOrTypeTraitExpr>(statement))
    return;
  if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement);
      declared != nullptr &&
      llvm::any_of(declared->decls(), [](const clang::Decl *each) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
        return variable != nullptr && variable->hasGlobalStorage();
      }))
    return; // (Its initializer is a constant.)
  for (clang::Stmt *&child : statement.children()) {
    if (child == nullptr)
      continue;
    auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(child);
    const auto *variable =
        reference == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    if (variable == nullptr) {
      globals(*child);
      continue;
    }
    if (!variable->hasGlobalStorage() ||
        variable->getTLSKind() != clang::VarDecl::TLS_None ||
        ast.getBaseElementType(variable->getType()).isConstQualified() ||
        ast.getSourceManager().isInSystemHeader(variable->getLocation()))
      continue;
    const auto [at, added] =
        globalNames.try_emplace(reference, unit.aloneUses.size());
    if (added)
      unit.aloneUses.emplace_back();
    rewrites.push_back({.node = nullptr,
                        .original = reference,
                        .replacement = wrap(AloneMarker, reference, at->second),
                        .slot = &child});
    rewrites.back().apply();
  }
}

void TypeMarks::asks(const clang::DeclRefExpr &name, const std::string &text) {
  if (const auto at = globalNames.find(&name); at != globalNames.end())
    unit.aloneUses[at->second] = {.text = text, .asked = true};
}

static bool startsThread(const clang::Stmt &statement) {
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement)) {
    const core::LibraryMatch row = rowOf(*call);
    if (row.entry != nullptr && row.entry->spawn)
      return true;
  }
  return llvm::any_of(statement.children(), [](const clang::Stmt *child) {
    return child != nullptr && startsThread(*child);
  });
}

void TypeMarks::parts(clang::Stmt &statement) {
  // (Before the marks are around them.)
  for (clang::Stmt *child : statement.children())
    if (child != nullptr)
      parts(*child);
  if (auto *call = llvm::dyn_cast<clang::CallExpr>(&statement)) {
    const auto children = call->children();
    unsigned index = 0;
    for (clang::Stmt *&child :
         llvm::make_range(std::next(children.begin()), children.end())) {
      auto *pointer = llvm::cast<clang::Expr>(child);
      const clang::QualType type = pointer->IgnoreParenImpCasts()->getType();
      const auto *record = type->isPointerType()
                               ? type->getPointeeType()->getAsRecordDecl()
                               : nullptr;
      if (record != nullptr && record->isCompleteDefinition() &&
          llvm::any_of(record->fields(), [](const clang::FieldDecl *field) {
            return field->getType()->isPointerType();
          })) {
        lentCalls.try_emplace({call, index}, unit.lentParts.size());
        rewrites.push_back({.node = nullptr,
                            .original = pointer,
                            .replacement = this->call(PartsMarker, pointer,
                                                      unit.lentParts.size(),
                                                      pointer->getExprLoc()),
                            .slot = &child});
        rewrites.back().apply();
        unit.lentParts.emplace_back();
      }
      ++index;
    }
  }
}

void TypeMarks::apart(const SafeUnit::Lent &lent) {
  if (const auto at = lentCalls.find({lent.call, lent.index});
      at != lentCalls.end())
    unit.lentParts[at->second] = lent.parts;
}

void TypeMarks::lends(clang::Stmt **slot) {
  auto *address = llvm::cast<clang::Expr>(*slot);
  rewrites.push_back(
      {.node = nullptr,
       .original = address,
       .replacement = call(LendMarker, address, 0, address->getExprLoc()),
       .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::whole(clang::Stmt **slot, std::uint64_t size) {
  auto *object = llvm::cast<clang::Expr>(*slot);
  rewrites.push_back({.node = nullptr,
                      .original = object,
                      .replacement = wrap(WholeMarker, object, size),
                      .slot = slot});
  rewrites.back().apply();
}

std::string TypeMarks::allocatedFor(const clang::CallExpr &call) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (callee == nullptr || callee->getIdentifier() == nullptr ||
      !unit.allocators.contains(callee->getName()))
    return {};
  // (Amendment 40 of RFC 0054: a block that is allocated as its first part.)
  const clang::CastExpr *as = converted.lookup(&call);
  if (beginning.contains(as))
    return {};
  const clang::QualType type =
      clang::infer_alloc::inferPossibleType(&call, ast, as);
  if (type.isNull() || type->isVoidType())
    return {};
  layouts.allocated.push_back(type);
  const auto named = clang::infer_alloc::getAllocTokenMetadata(type, ast);
  return named ? named->TypeName.str().str() : std::string();
}

void TypeMarks::around(clang::CallExpr &call, std::uint64_t index) {
  kept(&*call.child_begin(), index);
}

void TypeMarks::closes(const clang::CallExpr &copy) {
  if (const auto copied = copies.find(&copy); copied != copies.end())
    unit.movedElements[copied->second].released = true;
}

void TypeMarks::compare(const clang::BinaryOperator &assign) {
  if (const auto taken = unlinked.find(&assign); taken != unlinked.end())
    unit.unlinked[taken->second].compared = true;
}

/// `__builtin_is_constant_evaluated() ? plain : marked`: a mark is a call
/// of a function that is not `constexpr`, and the body it is in may be one
/// the compiler evaluates (a `constexpr` function's, a lambda's), which it
/// then does from `plain`. The code generator emits the arm that is not
/// constant alone.
clang::Expr *TypeMarks::unlessConstant(clang::Expr *plain,
                                       clang::Expr *arrival) {
  if (constantEvaluated == nullptr) {
    clang::ASTContext::GetBuiltinTypeError error = clang::ASTContext::GE_None;
    const unsigned builtin = clang::Builtin::BI__builtin_is_constant_evaluated;
    const clang::QualType type = ast.GetBuiltinType(builtin, error);
    if (error != clang::ASTContext::GE_None || type.isNull())
      return arrival;
    constantEvaluated = clang::FunctionDecl::Create(
        ast, ast.getTranslationUnitDecl(), {}, {},
        clang::DeclarationName(
            &ast.Idents.get(ast.BuiltinInfo.getName(builtin))),
        type, ast.getTrivialTypeSourceInfo(type), clang::SC_Extern);
    constantEvaluated->addAttr(
        clang::BuiltinAttr::CreateImplicit(ast, builtin));
    constantEvaluated->addAttr(clang::NoThrowAttr::CreateImplicit(ast));
    constantEvaluated->setImplicit();
  }
  const clang::SourceLocation at = plain->getExprLoc();
  auto *reference = clang::DeclRefExpr::Create(
      ast, clang::NestedNameSpecifierLoc(), {}, constantEvaluated, false, at,
      constantEvaluated->getType(), clang::VK_LValue);
  auto *callee = clang::ImplicitCastExpr::Create(
      ast, ast.getPointerType(constantEvaluated->getType()),
      clang::CK_FunctionToPointerDecay, reference, nullptr, clang::VK_PRValue,
      clang::FPOptionsOverride());
  auto *constant =
      clang::CallExpr::Create(ast, callee, {}, ast.BoolTy, clang::VK_PRValue,
                              at, clang::FPOptionsOverride());
  auto *either = new (ast) clang::ConditionalOperator(
      constant, at, plain, at, arrival, plain->getType(), plain->getValueKind(),
      clang::OK_Ordinary);
  rewritten.insert(constant);
  rewritten.insert(either);
  return either;
}

void TypeMarks::undo() {
  for (const Rewrite &rewrite : llvm::reverse(rewrites))
    rewrite.undo();
}

void TypeMarks::redo() {
  for (const Rewrite &rewrite : rewrites)
    rewrite.apply();
}

namespace {

/// Walks the code of one function, without the bodies of its generic lambdas:
/// each instance of one is made from that text, and has its own marks.
template <typename Derived>
class OwnCodeVisitor : public CodeVisitor<Derived> {
public:
  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseLambdaExpr(clang::LambdaExpr *lambda) {
    if (!lambda->isGenericLambda())
      return clang::RecursiveASTVisitor<Derived>::TraverseLambdaExpr(lambda);
    return llvm::all_of(lambda->capture_inits(), [this](clang::Expr *captured) {
      return this->getDerived().TraverseStmt(captured);
    });
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  friend Derived;
  OwnCodeVisitor() = default;
};

/// Finds the forms one safe function's body marks.
class Marker final : public OwnCodeVisitor<Marker> {
public:
  Marker(TypeMarks &marks, clang::ASTContext &ast, const clang::Stmt *body)
      : marks(marks), ast(ast), replaced(body, ast) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  bool VisitStmt(clang::Stmt *statement) {
    unused.visit(*statement);
    return true;
  }

  bool VisitCastExpr(clang::CastExpr *cast) {
    // (RFC 0055 amendment 17: what an allocation is for, if its size says
    // nothing.)
    if (cast->getType()->isPointerType() &&
        !cast->getType()->isVoidPointerType())
      if (const auto *made = llvm::dyn_cast<clang::CallExpr>(
              cast->getSubExpr()->IgnoreParenCasts()))
        marks.converted.try_emplace(made, cast);
    if (marks.seen(cast) || marks.passing.contains(cast))
      return true;
    const auto conversion = checkedConversion(*cast, ast);
    if (!conversion)
      return recordsVoid(*cast);
    SafeUnit::CheckedCast record;
    record.type = opaqueRecord(conversion->target)
                      ? marks.layouts.layoutOfName(conversion->target)
                      : marks.layouts.layoutOf(conversion->target);
    if (record.type.empty())
      return true;
    record.delta = conversion->delta;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(
            cast->getSubExpr()->IgnoreParenCasts());
        call != nullptr && record.delta == 0) {
      record.size = sizeOfResult(*call, ast);
      record.arguments = call->getNumArgs();
      // (A size that is written down is that of an object.)
      record.mayBeEmpty =
          (record.size ||
           hasAnnotation(annotationsOf(call->getCallReturnType(ast), ast),
                         OwnedAnnotation)) &&
          llvm::any_of(call->arguments(), [&](const clang::Expr *each) {
            clang::Expr::EvalResult known;
            return each->getType()->isIntegerType() &&
                   (!each->EvaluateAsInt(known, ast) ||
                    known.Val.getInt().isZero());
          });
    }
    if (conversion->polymorphic && ast.getLangOpts().RTTI) {
      record.polymorphic = true;
      record.derivedInfo = marks.layouts.typeInformation(conversion->target);
      record.baseInfo = marks.layouts.typeInformation(conversion->source);
      // The classes' type information, which the check names, in the unit.
      if (marks.markVTable)
        for (const clang::QualType each :
             {conversion->target, conversion->source})
          if (const auto *named = each->getAsCXXRecordDecl())
            marks.markVTable(*named, cast->getExprLoc());
    }
    const std::uint64_t index = marks.unit.casts.size();
    marks.unit.casts.push_back(std::move(record));
    clang::Expr *original = cast->getSubExpr();
    clang::Expr *from = original;
    if (marks.beginning.contains(cast)) {
      from = marks.wrap(MemoryMarker, original, marks.unit.memory.size());
      marks.unit.memory.push_back(
          {.kind = SafeUnit::Memory::Kind::Begins,
           .layout = marks.layouts.layoutOf(conversion->target)});
    }
    marks.add(cast, original, marks.wrap(CastMarker, from, index));
    return true;
  }

  bool VisitMemberExpr(clang::MemberExpr *member) {
    // RFC 0056 amendment 74: `std::end(local.items)` may be read from a place
    // that says nothing of it, where the bound is asked for.
    if (marks.unit.fast && ast.getLangOpts().CPlusPlus &&
        !subscripted.contains(member) && marks.places.endsAtMembers(*member))
      record(*member);
    if (unionAccess(*member) != nullptr)
      markAccess(*member, *llvm::cast<clang::MemberExpr>(
                              member->getBase()->IgnoreParenImpCasts()));
    return true;
  }

  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    for (const Replacements::Child &child :
         {replaced.childIn(*op), replaced.otherIn(*op)})
      if (child.link != nullptr)
        marks.child(*op, child);
    if (op->isAssignmentOp()) {
      writes.insert(op->getLHS()->IgnoreParens());
      if (op->getOpcode() == clang::BO_Assign && !ast.getLangOpts().CPlusPlus)
        marks.takes(op->getRHS());
      // (Before the marks below: the text of the left side is the program's.)
      if (op->getOpcode() == clang::BO_Assign && !ast.getLangOpts().CPlusPlus) {
        clang::MemberExpr *link = unlinkedBy(*op, replaced, ast);
        // (`n->next = rest; if (n->prev) n->prev->next = n; else l->head = n;`:
        // whether `rest` was there, ownership knows.)
        const bool either = replaced.before(*op).link != nullptr;
        if (link != nullptr)
          marks.unlinks(*op, *link, replaced.perhapsPut(*op));
        if ((link == nullptr || either) && replaced.startsList(*op))
          marks.startsList(*op);
      }
      // RFC 0058 amendment 23. (A member says itself whether it owns.)
      if (op->getOpcode() == clang::BO_Assign && !ast.getLangOpts().CPlusPlus &&
          op->getLHS()->getType()->isPointerType() &&
          !llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(
              op->getLHS()->IgnoreParens()) &&
          op->getRHS()->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull) ==
              clang::Expr::NPCK_NotNull)
        marks.gives(*op);
      if (auto *member =
              llvm::dyn_cast<clang::MemberExpr>(op->getLHS()->IgnoreParens());
          member != nullptr && nodeMember(*member) != nullptr &&
          op->getOpcode() == clang::BO_Assign && !ast.getLangOpts().CPlusPlus &&
          ownerLink(*member->getMemberDecl(), ast))
        marks.starts(*member);
      // (`*q->tail = job`)
      if (auto *slot = llvm::dyn_cast<clang::UnaryOperator>(
              op->getLHS()->IgnoreParens());
          slot != nullptr && slot->getOpcode() == clang::UO_Deref &&
          op->getOpcode() == clang::BO_Assign && !ast.getLangOpts().CPlusPlus)
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
                slot->getSubExpr()->IgnoreParenImpCasts());
            member != nullptr && member->getType()->isPointerType() &&
            hasAnnotation(
                annotationsOf(
                    member->getMemberDecl()->getType()->getPointeeType(), ast),
                OwnedAnnotation))
          marks.startsSlot(*slot);
      markTagStore(*op->getLHS());
      if (op->getType()->isRecordType() && holdsLendable(op->getType()))
        marks.whole(&*op->child_begin(), sizeOf(op->getType()));
    }
    return true;
  }
  /// (Amendment 35: `a = b` of a C++ class with a tagged union.)
  bool VisitCXXOperatorCallExpr(clang::CXXOperatorCallExpr *call) {
    if (call->getOperator() == clang::OO_Equal && call->getNumArgs() == 2 &&
        call->getArg(0)->isGLValue() &&
        holdsLendable(call->getArg(0)->getType()))
      marks.whole(&*std::next(call->child_begin()),
                  sizeOf(call->getArg(0)->getType()));
    return true;
  }
  bool VisitCompoundAssignOperator(clang::CompoundAssignOperator *op) {
    writes.insert(op->getLHS()->IgnoreParens());
    markTagStore(*op->getLHS());
    return true;
  }
  bool VisitUnaryOperator(clang::UnaryOperator *op) {
    if (op->isIncrementDecrementOp()) {
      writes.insert(op->getSubExpr()->IgnoreParens());
      markTagStore(*op->getSubExpr());
    }
    // §1.2: any address of a local struct or array may come back to a
    // conversion through a pointer variable.
    // (In C++ only an address that becomes a `void *`, or a local seen as
    // its base: a typed pointer converts down only by a class's rules.)
    // (A `char` too, RFC 0056 amendment 62: what has no record is a string.)
    if (op->getOpcode() == clang::UO_AddrOf &&
        (!ast.getLangOpts().CPlusPlus ||
         byteType(op->getSubExpr()->getType())) &&
        !lent.contains(op) && !marks.seen(op))
      record(*op->getSubExpr());
    if (op->getOpcode() == clang::UO_AddrOf && !lent.contains(op) &&
        !marks.seen(op))
      leavesArray(*op->getSubExpr());
    return true;
  }
  bool VisitArraySubscriptExpr(clang::ArraySubscriptExpr *subscript) {
    // (Visited before its base: an element read in place is no address.)
    subscripted.insert(subscript->getBase()->IgnoreParens());
    subscripted.insert(subscript->getBase()->IgnoreParenImpCasts());
    return true;
  }
  bool VisitCXXForRangeStmt(clang::CXXForRangeStmt *loop) {
    if (loop->getRangeInit() != nullptr)
      subscripted.insert(loop->getRangeInit()->IgnoreParenImpCasts());
    return true;
  }

  bool VisitImplicitCastExpr(clang::ImplicitCastExpr *cast) {
    if (!ast.getLangOpts().CPlusPlus)
      marks.copied(*cast);
    switch (cast->getCastKind()) {
    case clang::CK_ArrayToPointerDecay:
      // (In C++ an array given as a typed pointer stays in its plain frame:
      // one that becomes a `void *` is recorded there.)
      if (subscripted.contains(cast) || lent.contains(cast))
        break;
      if (ast.getLangOpts().CPlusPlus)
        leavesArray(*cast->getSubExpr());
      else
        record(*cast->getSubExpr());
      break;
    case clang::CK_DerivedToBase:
    case clang::CK_UncheckedDerivedToBase:
      // A local seen as its base, which a downcast may convert back.
      // (Amendment 54: a class of the standard library is converted back by
      // the library, which asks nothing: `it != m.end()` compares a hash
      // table's iterators as their base.)
      if (const auto *whole =
              cast->getSubExpr()->getType()->getAsCXXRecordDecl();
          cast->getSubExpr()->isGLValue() &&
          (whole == nullptr || whole->isPolymorphic() || !isStandard(*whole)))
        record(*cast->getSubExpr());
      break;
    default:
      break;
    }
    return true;
  }
  /// C++: a local, or a member of one, of a class this unit derives a class
  /// from (without virtual functions: those are checked by their vtable),
  /// bound to a reference or given as a pointer, may be converted down.
  bool VisitCallExpr(clang::CallExpr *call) {
    if (!ast.getLangOpts().CPlusPlus) {
      for (clang::Expr *argument : call->arguments())
        marks.takes(argument);
      marks.fills(*call);
      marks.keeps(*call);
    }
    if (const auto *indexed = llvm::dyn_cast<clang::CXXOperatorCallExpr>(call);
        indexed != nullptr && indexed->getOperator() == clang::OO_Subscript)
      subscripted.insert(indexed->getArg(0)->IgnoreParenImpCasts());
    if (movesElements(*call, ast))
      marks.moved(*call, &*std::next(call->child_begin()));
    marks.drops(*call);
    lends(*call);
    lendsUnions(*call);
    recordsPassed(*call);
    // (In C every address taken is recorded where it is taken.)
    if (!ast.getLangOpts().CPlusPlus)
      return true;
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee != nullptr &&
        ast.getSourceManager().isInSystemHeader(callee->getLocation())) {
      // (`std::begin(table.rows)`, `std::span(table.rows)`,
      // `std::as_const(table)`, `table.rows.data()`: what an algorithm returns
      // is not made of an array that it is given.)
      const clang::QualType result = callee->getReturnType();
      const auto *element = llvm::dyn_cast<clang::CXXOperatorCallExpr>(call);
      const bool returns = element == nullptr &&
                           (result->isPointerType() || result->isRecordType());
      leavesArrays(callee, {call->getArgs(), call->getNumArgs()}, returns);
      if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
          returns && member != nullptr &&
          onlyArray(member->getImplicitObjectArgument()->getType()))
        leavesArray(*member->getImplicitObjectArgument());
      if (element == nullptr && result->isReferenceType())
        for (const clang::Expr *each : call->arguments())
          leavesArray(*each);
    }
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      const clang::Expr *argument = call->getArg(i)->IgnoreParenImpCasts();
      if (argument->isGLValue() && callee != nullptr &&
          i < callee->getNumParams() &&
          callee->getParamDecl(i)->getType()->isReferenceType() &&
          derivedFrom(argument->getType()))
        record(*argument);
    }
    return true;
  }
  // (The form that was written, which is the one visited, has no conversions.)
  bool VisitInitListExpr(clang::InitListExpr *list) {
    for (const clang::Expr *each : list->inits())
      if (const auto *given = llvm::dyn_cast<clang::DesignatedInitExpr>(each))
        leavesInList(*given->getInit());
      else
        leavesInList(*each);
    return true;
  }
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *made) {
    // (A copy of a local keeps no address of it.)
    if (!made->getConstructor()->isCopyOrMoveConstructor() ||
        !made->getConstructor()->isDefaulted())
      leavesArrays(made->getConstructor(),
                   {made->getArgs(), made->getNumArgs()}, /*returns=*/true);
    return true;
  }
  bool VisitLambdaExpr(clang::LambdaExpr *lambda) {
    for (const auto &[capture, value] :
         llvm::zip(lambda->captures(), lambda->capture_inits()))
      if (value != nullptr && capture.capturesVariable() &&
          capture.getCaptureKind() == clang::LCK_ByRef)
        leavesArray(*value);
    return true;
  }
  bool VisitReturnStmt(clang::ReturnStmt *exit) {
    if (exit->getRetValue() != nullptr && !ast.getLangOpts().CPlusPlus)
      marks.takes(exit->getRetValue());
    return true;
  }
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (variable->hasInit() && variable->hasLocalStorage() &&
        !ast.getLangOpts().CPlusPlus)
      marks.takes(variable->getInit());
    if (ast.getLangOpts().CPlusPlus && variable->getType()->isReferenceType() &&
        variable->getInit() != nullptr) {
      // (Not what a range-based `for` declares.)
      if (!variable->isImplicit() && !variable->isCXXForRangeDecl())
        leavesArray(*variable->getInit());
      const clang::Expr *bound = variable->getInit()->IgnoreParenImpCasts();
      if (bound->isGLValue() && derivedFrom(bound->getType()))
        record(*bound);
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

private:
  /// The calls whose results nothing uses.
  UnusedCalls unused;
  TypeMarks &marks;
  clang::ASTContext &ast;
  Replacements replaced;
  llvm::DenseSet<const clang::Expr *> writes;
  llvm::DenseSet<const clang::Expr *> subscripted;
  /// RFC 0057 §5.1: the arguments lent to a function with a contract.
  llvm::DenseSet<const clang::Expr *> lent;

  /// Whether a class the unit has parsed derives from `type`, a class
  /// without virtual functions (a downcast's source).
  bool derivedFrom(clang::QualType type) {
    const auto *base = type->getAsCXXRecordDecl();
    if (base == nullptr || base->getDefinition() == nullptr ||
        base->isPolymorphic())
      return false;
    return marks.bases().contains(base->getCanonicalDecl());
  }

  /// The struct a tagged union's member is reached from: a pointer the
  /// access goes through, or an lvalue of the struct.
  void markAccess(clang::MemberExpr &member, clang::MemberExpr &field) {
    if (marks.seen(&field))
      return;
    const auto tagged =
        taggedUnion(*llvm::cast<clang::FieldDecl>(field.getMemberDecl()));
    const auto *chosen =
        llvm::dyn_cast<clang::FieldDecl>(member.getMemberDecl());
    if (!tagged || chosen == nullptr)
      return;
    clang::Expr *base = field.getBase();
    // (A struct that is a temporary has no address to mark.)
    if (!field.isArrow() && !base->isGLValue())
      return;
    SafeUnit::TaggedAccess access;
    access.tagOffset = tagged->tagOffset;
    access.tagWidth = tagged->tagWidth;
    access.mask = tagged->mask;
    if (const auto found = tagged->when.find(chosen);
        found != tagged->when.end())
      access.values = found->second;
    access.member = memberName(*chosen);
    access.tag = tagged->tagName;
    access.write = writes.contains(&member);
    const std::uint64_t index = marks.unit.taggedAccesses.size();
    marks.unit.taggedAccesses.push_back(std::move(access));
    marks.add(&field, base, marks.wrap(MemberMarker, base, index));
  }

  void markTagStore(clang::Expr &target) {
    auto *member = llvm::dyn_cast<clang::MemberExpr>(target.IgnoreParens());
    if (member == nullptr || marks.seen(member))
      return;
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr)
      return;
    const auto unions = taggedBy(*field);
    if (unions.empty())
      return;
    clang::Expr *base = member->getBase();
    if (!member->isArrow() && !base->isGLValue())
      return;
    const std::uint64_t index = marks.unit.tagStores.size();
    SafeUnit::TagStore store{.tagOffset = unions.front().tagOffset,
                             .tagWidth = unions.front().tagWidth,
                             .unions = {}};
    for (const TaggedUnion &tagged : unions)
      store.unions.push_back({.mask = tagged.mask,
                              .offset = tagged.unionOffset,
                              .size = tagged.unionSize,
                              .lendable = lendable(*tagged.field)});
    marks.unit.tagStores.push_back(std::move(store));
    marks.add(member, base, marks.wrap(TagMarker, base, index));
  }

  [[nodiscard]] std::uint64_t sizeOf(clang::QualType type) const {
    return static_cast<std::uint64_t>(
        ast.getTypeSizeInChars(type.getNonReferenceType()).getQuantity());
  }

  /// Amendment 35: the unions that `call` is lent, and what a function of the C
  /// library writes that may have such in it.
  void lendsUnions(clang::CallExpr &call) {
    const auto slot = [&](unsigned index) {
      return &*std::next(call.child_begin(), index + 1);
    };
    for (unsigned i = 0; i < call.getNumArgs(); ++i)
      if (const clang::MemberExpr *member =
              lentMember(call, i, unused.contains(call), ast);
          member != nullptr && lendable(*llvm::cast<clang::FieldDecl>(
                                   unionAccess(*member)->getMemberDecl())))
        marks.lends(slot(i));
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const auto match = callee != nullptr && callee->getIdentifier() != nullptr
                           ? libraryRowOf(*callee, call.getNumArgs())
                           : std::nullopt;
    if (!match || match->entry == nullptr)
      return;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const int row = match->rowArgument(i);
      const clang::QualType given =
          call.getArg(i)->IgnoreParenImpCasts()->getType();
      if (row < 0 ||
          static_cast<std::size_t>(row) >= match->entry->params.size() ||
          !given->isPointerType() || !holdsLendable(given->getPointeeType()))
        continue;
      const core::LibraryParam &parameter =
          match->entry->params[static_cast<std::size_t>(row)];
      if (parameter.access == core::LibraryParam::Access::Write ||
          parameter.access == core::LibraryParam::Access::ReadWrite)
        marks.whole(slot(i), 0);
    }
  }

  /// Whether a value of `type` is an array or holds one (a member, a base's
  /// member, an element's). A class of the library (`std::string`'s short
  /// buffer) holds none of the program's: its functions bound what they
  /// return as the library says, and recording every such local passed on
  /// cost the interpreter of RFC 0054's G3 a third of its time (G8).
  bool holdsArray(clang::QualType type, unsigned depth = 0,
                  bool bytes = true) const {
    type = type.getCanonicalType();
    // (RFC 0056 amendment 62: and a `char`, as bytes with no record are one
    // string.)
    if (type->isArrayType() || (bytes && byteType(type)))
      return true;
    const clang::RecordDecl *record = type->getAsRecordDecl();
    if (record == nullptr || depth > 6)
      return false;
    record = record->getDefinition();
    if (record == nullptr)
      return false;
    if (ast.getSourceManager().isInSystemHeader(record->getLocation()))
      return depth != 0 && (PointerPlaces::arrayOfStructs(type, ast) ||
                            (!bytes && onlyArray(type)));
    if (const auto *klass = llvm::dyn_cast<clang::CXXRecordDecl>(record))
      for (const clang::CXXBaseSpecifier &base : klass->bases())
        if (holdsArray(base.getType(), depth + 1, bytes))
          return true;
    return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
      return holdsArray(field->getType(), depth + 1, bytes);
    });
  }

  /// Whether `type` is a class of the library that is an array alone.
  static bool onlyArray(clang::QualType type) {
    const auto *record = type->getAsCXXRecordDecl();
    record = record != nullptr ? record->getDefinition() : nullptr;
    return record != nullptr && isStandard(*record) && !record->field_empty() &&
           record->field_begin()->getType()->isArrayType() &&
           std::next(record->field_begin()) == record->field_end();
  }

  /// The local that `lvalue` is, or is a part of; null for any other.
  static const clang::VarDecl *localOf(const clang::Expr &lvalue) {
    const clang::Expr *at = lvalue.IgnoreParenImpCasts();
    while (true) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at);
          member != nullptr && !member->isArrow()) {
        at = member->getBase()->IgnoreParenImpCasts();
        continue;
      }
      if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(at);
          subscript != nullptr && subscript->getBase()
                                      ->IgnoreParenImpCasts()
                                      ->getType()
                                      ->isArrayType()) {
        at = subscript->getBase()->IgnoreParenImpCasts();
        continue;
      }
      // (`rows[1]`, `rows.front()` of a `std::array`, which holds them.)
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(at);
          call != nullptr && call->isGLValue()) {
        const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
        const clang::Expr *object = nullptr;
        if (member != nullptr)
          object = member->getImplicitObjectArgument();
        else if (llvm::isa<clang::CXXOperatorCallExpr>(call) &&
                 call->getNumArgs() != 0)
          object = call->getArg(0);
        if (object != nullptr && object->isGLValue() &&
            onlyArray(object->getType())) {
          at = object->IgnoreParenImpCasts();
          continue;
        }
      }
      // (`auto [rows, count] = table;`)
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(at);
      const auto *part =
          named != nullptr
              ? llvm::dyn_cast<clang::BindingDecl>(named->getDecl())
              : nullptr;
      if (part != nullptr && part->getBinding() != nullptr) {
        at = part->getBinding()->IgnoreParenImpCasts();
        continue;
      }
      break;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(at);
    const auto *variable =
        named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                         : nullptr;
    return variable != nullptr && variable->hasLocalStorage() ? variable
                                                              : nullptr;
  }

  /// RFC 0056 amendment 76, C++: a pointer or a reference is made to `lvalue`,
  /// and goes where this function does not follow it. If that is a part of a
  /// local that has an array in it, or such a local, its redzone does not say
  /// where the array ends.
  void leavesArray(const clang::Expr &lvalue) {
    if (!marks.unit.foundBounds || !ast.getLangOpts().CPlusPlus ||
        !lvalue.isGLValue())
      return;
    const clang::VarDecl *variable = localOf(lvalue);
    if (variable == nullptr)
      return;
    clang::QualType type =
        ast.getBaseElementType(variable->getType().getNonReferenceType());
    while (onlyArray(type))
      type = ast.getBaseElementType(type->getAsCXXRecordDecl()
                                        ->getDefinition()
                                        ->field_begin()
                                        ->getType());
    const bool whole =
        lvalue.IgnoreParenImpCasts()->getType()->isArrayType() &&
        llvm::isa<clang::DeclRefExpr>(lvalue.IgnoreParenImpCasts());
    if (!whole && type->isRecordType() &&
        holdsArray(type, /*depth=*/0, /*bytes=*/false))
      record(lvalue);
  }

  void leavesInList(const clang::Expr &given) {
    if (!given.isGLValue() || !given.getType()->isArrayType() ||
        llvm::isa<clang::StringLiteral>(given.IgnoreParens()))
      return;
    if (ast.getLangOpts().CPlusPlus)
      leavesArray(given);
    else
      record(given);
  }

  /// The same of what a constructor of the program is given, and what a
  /// function of the library passes on to one (`emplace_back(table)`).
  void leavesArrays(const clang::FunctionDecl *callee,
                    llvm::ArrayRef<const clang::Expr *> arguments,
                    bool returns) {
    const bool library =
        callee != nullptr &&
        ast.getSourceManager().isInSystemHeader(callee->getLocation());
    const clang::FunctionDecl *pattern =
        library ? callee->getTemplateInstantiationPattern() : nullptr;
    const unsigned fixed =
        pattern == nullptr || pattern->param_empty() ||
                !pattern->parameters().back()->isParameterPack()
            ? static_cast<unsigned>(arguments.size())
            : pattern->getNumParams() - 1;
    // (`std::pair<const T *, int>(table.rows, 4)` makes a pointer of an array.)
    const auto forwards = [&](unsigned index) {
      const clang::QualType type =
          pattern != nullptr && index < fixed && index < pattern->getNumParams()
              ? pattern->getParamDecl(index)->getType()
              : clang::QualType();
      return !type.isNull() && type->isRValueReferenceType() &&
             type->getPointeeType()->isTemplateTypeParmType();
    };
    for (const auto &[index, argument] : llvm::enumerate(arguments)) {
      const bool array =
          argument->getType()->isArrayType() || onlyArray(argument->getType());
      if (!library || index >= fixed || (returns && array) ||
          (array && forwards(static_cast<unsigned>(index))))
        leavesArray(*argument);
    }
  }

  /// RFC 0057 §5.1: the contract of the function called, when the argument
  /// at `index` is lent to it for the call: a typed pointer its parameter
  /// does not keep. Code WeaveC did not compile asks for no bound and
  /// makes no checked conversion.
  [[nodiscard]] bool lentTo(const clang::FunctionDecl *contract,
                            unsigned index) const {
    if (contract == nullptr || index >= contract->getNumParams())
      return false;
    const clang::QualType type = contract->getParamDecl(index)->getType();
    return type->isPointerType() && !type->isVoidPointerType() &&
           !type->isFunctionPointerType() &&
           !hasAnnotation(annotationsOf(type, ast), EscapesAnnotation);
  }

  /// Amendment 44: `memcpy(&value, p, sizeof value);`: a function of the
  /// table asks for no record, and leaves no pointer to the local behind. One
  /// that calls the program (`qsort`) may hand it on.
  void lendsLibrary(const clang::CallExpr &call) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || callee->getIdentifier() == nullptr ||
        programDefines(*callee, ast) ||
        llvm::any_of(call.arguments(), [](const clang::Expr *argument) {
          const clang::QualType type = argument->getType();
          return type->isFunctionPointerType() || type->isFunctionType();
        }))
      return;
    const auto match = libraryRowOf(*callee, call.getNumArgs());
    if (!match || match->entry == nullptr)
      return;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      if (match->rowArgument(i) < 0 ||
          leavesPointer(call, i, unused.contains(call), *match))
        continue;
      const clang::Expr *argument = call.getArg(i)->IgnoreParens();
      while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(argument)) {
        if (cast->getCastKind() == clang::CK_ArrayToPointerDecay ||
            !cast->getType()->isPointerType())
          break;
        argument = cast->getSubExpr()->IgnoreParens();
      }
      lent.insert(argument);
    }
  }

  /// (Visited before its arguments: an address lent for the call is none
  /// that §1.2 records.)
  void lends(const clang::CallExpr &call) {
    lendsLibrary(call);
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const clang::FunctionDecl *contract =
        callee != nullptr ? contractDeclaration(*callee) : nullptr;
    if (contract == nullptr)
      return;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      if (!lentTo(contract, i))
        continue;
      const clang::Expr *argument = call.getArg(i)->IgnoreParens();
      // (A conversion that only adds `const`.)
      while (const auto *cast =
                 llvm::dyn_cast<clang::ImplicitCastExpr>(argument)) {
        if (cast->getCastKind() != clang::CK_NoOp)
          break;
        argument = cast->getSubExpr()->IgnoreParens();
      }
      lent.insert(argument);
    }
  }

  /// Amendment 76: whether a function of the C++ library may keep the pointer
  /// that is its argument `index`, or give it back: one that takes a reference
  /// to it (`v.push_back(p)`, `make_tuple(p, n)`), and one whose result is a
  /// pointer (`std::find(a, a + n, x)`). Another only reads through it.
  [[nodiscard]] static bool keptByLibrary(const clang::CallExpr &call,
                                          const clang::FunctionDecl &callee,
                                          unsigned index) {
    if (builtinOf(callee) != 0)
      return false;
    // (The object of a member operator is its first argument.)
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    const unsigned first = llvm::isa<clang::CXXOperatorCallExpr>(call) &&
                                   method != nullptr &&
                                   method->isImplicitObjectMemberFunction()
                               ? 1
                               : 0;
    if (index < first || index - first >= callee.getNumParams())
      return false;
    const clang::QualType type = callee.getParamDecl(index - first)->getType();
    if (call.getType()->isPointerType() && type->isPointerType())
      return true;
    return type->isReferenceType() && type->getPointeeType()->isPointerType();
  }

  /// RFC 0056 §4: a local array, or a local that holds one, whose address
  /// is passed to a function of the program (which may hand it to code
  /// that asks for its bound and holds none): recorded for its scope.
  void recordsPassed(const clang::CallExpr &call) {
    if (!marks.unit.foundBounds)
      return;
    const clang::FunctionDecl *callee = call.getDirectCallee();
    // (The library's functions are given their ranges as the library says.)
    if (callee != nullptr &&
        (builtinOf(*callee) != 0 ||
         ast.getSourceManager().isInSystemHeader(callee->getLocation()))) {
      if (ast.getLangOpts().CPlusPlus)
        for (unsigned i = 0; i < call.getNumArgs(); ++i)
          if (!keptByLibrary(call, *callee, i)) {
            const clang::Expr *argument = call.getArg(i)->IgnoreParens();
            lent.insert(argument);
            lent.insert(argument->IgnoreParenImpCasts());
            // (`print(table.name)`: the pointer that the array becomes.)
            while (const auto *cast =
                       llvm::dyn_cast<clang::ImplicitCastExpr>(argument)) {
              lent.insert(cast);
              argument = cast->getSubExpr()->IgnoreParens();
            }
          }
      return;
    }
    const auto passed = [&](const clang::Expr &argument) {
      const clang::Expr *at = argument.IgnoreParenCasts();
      const clang::Expr *object = nullptr;
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(at);
          address != nullptr && address->getOpcode() == clang::UO_AddrOf)
        object = address->getSubExpr();
      else if (at->isGLValue() && (at->getType()->isArrayType() ||
                                   argument.IgnoreParens()->isGLValue()))
        // An array that decays, or a local bound to a reference.
        object = at;
      if (object == nullptr)
        return;
      // The local the lvalue is part of.
      const clang::Expr *base = object->IgnoreParenImpCasts();
      while (true) {
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(base);
            member != nullptr && !member->isArrow()) {
          base = member->getBase()->IgnoreParenImpCasts();
          continue;
        }
        if (const auto *subscript =
                llvm::dyn_cast<clang::ArraySubscriptExpr>(base);
            subscript != nullptr && subscript->getBase()
                                        ->IgnoreParenImpCasts()
                                        ->getType()
                                        ->isArrayType()) {
          base = subscript->getBase()->IgnoreParenImpCasts();
          continue;
        }
        break;
      }
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(base);
      const auto *variable =
          named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                           : nullptr;
      if (variable != nullptr && variable->hasLocalStorage() &&
          holdsArray(variable->getType()))
        record(*object);
    };
    // RFC 0057 §5.1: what a function with a contract is lent for the call
    // needs no record (what it keeps may come back through a callback).
    const clang::FunctionDecl *contract =
        callee != nullptr ? contractDeclaration(*callee) : nullptr;
    unsigned index = 0;
    for (const clang::Expr *argument : call.arguments()) {
      const unsigned at = index++;
      if (lentTo(contract, at))
        continue;
      passed(*argument);
    }
    // (A member function is passed its object.)
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call))
      if (const clang::Expr *object = member->getImplicitObjectArgument();
          object != nullptr && object->isGLValue())
        if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
                object->IgnoreParenImpCasts());
            named != nullptr)
          if (const auto *variable =
                  llvm::dyn_cast<clang::VarDecl>(named->getDecl());
              variable != nullptr && variable->hasLocalStorage() &&
              holdsArray(variable->getType()))
            record(*object);
  }

  /// §1.2: a local whose address becomes a `void *`: `&local`, or an
  /// array local that decays.
  bool recordsVoid(const clang::CastExpr &cast) {
    if (cast.getCastKind() == clang::CK_BitCast &&
        cast.getType()->isVoidPointerType())
      addressTaken(*cast.getSubExpr(), /*toVoid=*/true);
    return true;
  }

  void addressTaken(const clang::Expr &expression, bool toVoid) {
    if (!toVoid)
      return;
    const clang::Expr *at = expression.IgnoreParens();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(at);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      if (!lent.contains(address))
        record(*address->getSubExpr());
      return;
    }
    if (const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(at);
        decay != nullptr &&
        decay->getCastKind() == clang::CK_ArrayToPointerDecay &&
        !lent.contains(decay))
      record(*decay->getSubExpr());
  }

  /// The local an lvalue (a local, a member of one, an array element of
  /// one) is part of, recorded for its scope.
  void record(const clang::Expr &lvalue) {
    // The local is marked (an implicit attribute), and its uses reach it as
    // `const`.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto *variable = const_cast<clang::VarDecl *>(localOf(lvalue));
    // Unresolved question 3: structs, unions, classes and arrays; a
    // scalar local's address converted back is believed.
    if (variable == nullptr || !variable->hasLocalStorage() ||
        variable->getType()->isReferenceType() ||
        variable->getType()->isVariableArrayType() ||
        annotation(*variable, RecordedAnnotation) != nullptr)
      return;
    const std::string key = marks.layouts.layoutOf(variable->getType());
    if (key.empty())
      return;
    const auto index =
        static_cast<std::int64_t>(marks.unit.recordedLocals.size());
    marks.unit.recordedLocals.push_back(key);
    const llvm::APSInt integer(
        llvm::APInt(64, static_cast<std::uint64_t>(index)),
        /*isUnsigned=*/false);
    auto *literal =
        clang::IntegerLiteral::Create(ast, integer, ast.LongLongTy, {});
    clang::Expr *argument =
        clang::ConstantExpr::Create(ast, literal, clang::APValue(integer));
    variable->addAttr(clang::AnnotateAttr::CreateImplicit(
        ast, RecordedAnnotation, &argument, 1));
  }
};

} // namespace

const llvm::DenseSet<const clang::CXXRecordDecl *> &TypeMarks::bases() {
  // The declarations parsed since the last question, namespaces included.
  std::vector<const clang::Decl *> fresh;
  const clang::Decl *each = basesRead != nullptr
                                ? basesRead->getNextDeclInContext()
                                : *ast.getTranslationUnitDecl()->decls_begin();
  for (; each != nullptr; each = each->getNextDeclInContext()) {
    fresh.push_back(each);
    basesRead = each;
  }
  const auto basesOf = [&](const clang::CXXRecordDecl &record) {
    if (!record.hasDefinition() || isStandard(record))
      return;
    for (const clang::CXXBaseSpecifier &base : record.getDefinition()->bases())
      if (const auto *decl = base.getType()->getAsCXXRecordDecl())
        knownBases.insert(decl->getCanonicalDecl());
  };
  // Every class: nested, local to a function, in a linkage block, a
  // template's pattern (its bases that do not depend on a parameter) and
  // the instances made so far.
  struct Reader final : CodeVisitor<Reader> {
    TypeMarks *self = nullptr;
    const std::function<void(const clang::CXXRecordDecl &)> *basesOf = nullptr;
    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
    [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
      return true;
    }
    bool VisitCXXRecordDecl(clang::CXXRecordDecl *record) {
      (*basesOf)(*record);
      return true;
    }
    bool VisitClassTemplateDecl(clang::ClassTemplateDecl *pattern) {
      self->classTemplates.push_back(pattern);
      return true;
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  };
  const std::function<void(const clang::CXXRecordDecl &)> reads = basesOf;
  Reader reader;
  reader.self = this;
  reader.basesOf = &reads;
  for (const clang::Decl *declaration : fresh)
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): read only.
    reader.TraverseDecl(const_cast<clang::Decl *>(declaration));
  // A template's instances made since it was read (a base that depends on
  // a parameter, `template <class T> struct D : T`).
  for (const clang::ClassTemplateDecl *pattern : classTemplates)
    for (const clang::ClassTemplateSpecializationDecl *instance :
         pattern->specializations())
      if (instance->hasDefinition() && instancesRead.insert(instance).second)
        basesOf(*instance);
  return knownBases;
}

namespace {

/// RFC 0056 §2: marks each pointer one safe function's body reads (the
/// value of a variable, of memory, a call's result) with its arrival.
class Arrivals final : public OwnCodeVisitor<Arrivals> {
public:
  Arrivals(TypeMarks &marks, const clang::CXXRecordDecl *closure)
      : marks(marks), closure(closure) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  bool VisitStmt(clang::Stmt *statement) {
    const auto *subscript =
        llvm::dyn_cast<clang::ArraySubscriptExpr>(statement);
    // `&a[i]` is a pointer into the array, whose accesses go on from there:
    // the index alone bounds the one access `a[i]`. C code walks all of a
    // two-dimensional array from `&a[0][0]`, and clears it from `a[0]`.
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(statement);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      const clang::Expr *place = address->getSubExpr()->IgnoreParens();
      addressed.insert(wholeOf(place));
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(place))
        given.insert(named->getDecl());
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement))
      markVoids(*call);
    findPositions(*statement);
    if (marks.unit.fast && marks.ast.getLangOpts().CPlusPlus) {
      findReferences(*statement);
      findKept(*statement);
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement))
      if (const clang::FunctionDecl *callee = call->getDirectCallee();
          callee != nullptr && (builtinOf(*callee) != 0 ||
                                marks.ast.getSourceManager().isInSystemHeader(
                                    callee->getLocation())))
        for (const clang::Expr *argument : call->arguments())
          if (const auto *row = llvm::dyn_cast<clang::ArraySubscriptExpr>(
                  argument->IgnoreParenCasts());
              row != nullptr && row->getType()->isArrayType()) {
            addressed.insert(wholeOf(row));
            libraryRows.insert(row);
          }
    for (clang::Stmt *&child : statement->children()) {
      const auto *expression = llvm::dyn_cast_or_null<clang::Expr>(child);
      // (An element that a class of the library gives, of an array.)
      if (expression != nullptr && marks.ast.getLangOpts().CPlusPlus)
        if (clang::ArraySubscriptExpr *element = marks.element(&child);
            element != nullptr) {
          if (referred.contains(expression))
            references.push_back(element);
          continue;
        }
      // (The read of an element that may be taken is marked inside: the
      // pointer it gives arrives as any other.)
      if (expression == nullptr ||
          (marks.seen(expression) && !marks.readsTaken(expression)))
        continue;
      if (!tailCalls.contains(expression) && arrives(*expression)) {
        marks.arrive(&child, expression->getType()->getPointeeType(),
                     voidArguments.lookup(expression));
        continue;
      }
      // (Of `(p++)`, what is in the parentheses, found next.)
      if (!llvm::isa<clang::ParenExpr>(expression) &&
          stepsInMemory(*expression))
        steps.push_back({.slot = &child, .local = localIn(*expression)});
      // (An array indexed where it is named is compared with its own
      // bound already, `index-out-of-bounds`, but one Clang takes as
      // flexible.)
      if (subscript != nullptr && subscript->getBase() == expression &&
          !addressed.contains(subscript) && !comparedElsewhere(*expression))
        continue;
      if (const auto bytes = extentOf(*expression))
        marks.extent(&child, *bytes);
      else if (const clang::QualType object = objectOf(*expression, *statement);
               !object.isNull())
        marks.arrive(&child, object);
    }
    return true;
  }
  /// The call of a `musttail` return is the function's last act: nothing
  /// stands between it and the return, and its result is the caller's to
  /// ask about.
  bool TraverseAttributedStmt(clang::AttributedStmt *statement) {
    if (llvm::any_of(statement->getAttrs(), [](const clang::Attr *attribute) {
          return llvm::isa<clang::MustTailAttr>(attribute);
        }))
      if (const auto *returned =
              llvm::dyn_cast<clang::ReturnStmt>(statement->getSubStmt());
          returned != nullptr && returned->getRetValue() != nullptr) {
        const clang::Expr *value = returned->getRetValue();
        for (const clang::Expr *each :
             {value, value->IgnoreParens(), value->IgnoreImplicit(),
              value->IgnoreParenImpCasts()})
          tailCalls.insert(each);
      }
    return clang::RecursiveASTVisitor<Arrivals>::TraverseAttributedStmt(
        statement);
  }
  /// A static local is initialized by a constant, which the code generator
  /// evaluates from the expression.
  bool TraverseVarDecl(clang::VarDecl *variable) {
    if (variable->hasGlobalStorage())
      return true;
    return clang::RecursiveASTVisitor<Arrivals>::TraverseVarDecl(variable);
  }
  /// Nothing is read where nothing is evaluated, or where the value is a
  /// constant the compiler has.
  static bool TraverseConstantExpr(clang::ConstantExpr *) { return true; }
  static bool
  TraverseUnaryExprOrTypeTraitExpr(clang::UnaryExprOrTypeTraitExpr *) {
    return true;
  }
  /// The code is made from a list as it was completed, in which a variable
  /// that it names is read (`(struct entry){name, size}`).
  bool TraverseInitListExpr(clang::InitListExpr *list,
                            DataRecursionQueue *queue = nullptr) {
    clang::InitListExpr *made =
        list->isSemanticForm() ? list : list->getSemanticForm();
    return TraverseSynOrSemInitListExpr(made != nullptr ? made : list, queue);
  }
  /// A builtin that asks about its argument's expression is given it as
  /// the program wrote it.
  bool TraverseCallExpr(clang::CallExpr *call) {
    switch (builtinCalled(*call)) {
    case clang::Builtin::BI__builtin_object_size:
    case clang::Builtin::BI__builtin_dynamic_object_size:
    case clang::Builtin::BI__builtin_constant_p:
      return true;
    default:
      return clang::RecursiveASTVisitor<Arrivals>::TraverseCallExpr(call);
    }
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

  /// The steps found, rewritten once what is inside them has been marked.
  void finish() {
    for (const Step &step : llvm::reverse(steps))
      if (step.local == nullptr || given.contains(step.local))
        marks.step(step.slot);
    for (const Step &each : llvm::reverse(positions))
      if (each.local == nullptr || given.contains(each.local))
        marks.position(each.slot, each.member);
    for (clang::Stmt **slot : llvm::reverse(kept))
      marks.holds(slot);
    // (What leads to a place was found after it, and is marked before it.)
    llvm::SmallPtrSet<const clang::Expr *, 8> marked;
    for (clang::Expr *place : llvm::reverse(references))
      if (marked.insert(place).second)
        marks.refer(*place);
  }

  /// RFC 0048 amendment 31: `bound`, what a reference is made to: the element
  /// or the object of a pointer that it is, or is part of, will be compared
  /// where the function does not hold it.
  void refers(clang::Expr *bound) {
    while (bound != nullptr) {
      bound = bound->IgnoreParens();
      if (!bound->isGLValue() || bound->getObjectKind() != clang::OK_Ordinary)
        return;
      if (auto *cast = llvm::dyn_cast<clang::CastExpr>(bound)) {
        bound = cast->getSubExpr();
      } else if (auto *full = llvm::dyn_cast<clang::FullExpr>(bound)) {
        bound = full->getSubExpr();
      } else if (const auto *either =
                     llvm::dyn_cast<clang::ConditionalOperator>(bound)) {
        refers(either->getTrueExpr());
        bound = either->getFalseExpr();
      } else if (const auto *two =
                     llvm::dyn_cast<clang::BinaryOperator>(bound)) {
        if (two->getOpcode() != clang::BO_Comma)
          return;
        bound = two->getRHS();
      } else if (auto *member = llvm::dyn_cast<clang::MemberExpr>(bound)) {
        const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        // (What a member refers to was compared where it was made.)
        if (field == nullptr || field->getType()->isReferenceType())
          return;
        if (member->isArrow()) {
          leads(*member, *member->getBase());
          return;
        }
        bound = member->getBase();
      } else if (auto *address = llvm::dyn_cast<clang::UnaryOperator>(bound)) {
        if (address->getOpcode() == clang::UO_Deref)
          leads(*address, *address->getSubExpr());
        return;
      } else if (auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(bound)) {
        clang::Expr *base = element->getBase();
        if (base->getType()->isVectorType())
          return;
        const bool array =
            base->IgnoreParenImpCasts()->getType()->isArrayType();
        if (!array || !within(*element)) {
          references.push_back(element);
          addressed.insert(wholeOf(element));
        }
        if (!array)
          return;
        bound = base->IgnoreParenImpCasts();
      } else {
        // (An element that a class of the library gives.)
        if (llvm::isa<clang::CXXOperatorCallExpr>(bound))
          referred.insert(bound);
        return;
      }
    }
  }

  /// `member(place)`: the pointer that is read, whose expression has no parent
  /// that would hold its own mark.
  void keepsRead(clang::Expr &initializer) {
    clang::Expr *read = initializer.IgnoreParens();
    if (auto *full = llvm::dyn_cast<clang::ExprWithCleanups>(read))
      read = full->getSubExpr()->IgnoreParens();
    if (auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(read);
        cast != nullptr && cast->getCastKind() == clang::CK_LValueToRValue)
      keeps(&*cast->child_begin());
  }

private:
  /// RFC 0048 amendment 31: what references are made to, from the outermost.
  std::vector<clang::Expr *> references;
  llvm::SmallPtrSet<const clang::Expr *, 8> referred;
  /// The variables that range-based `for`s declare, which are elements that
  /// the loop compared with the end.
  llvm::SmallPtrSet<const clang::VarDecl *, 4> looped;

  /// RFC 0056 amendment 74: the pointers to structs that are kept where they
  /// are believed to point to objects.
  std::vector<clang::Stmt **> kept;

  /// `slot` is given to what keeps it: the pointer that it is, or the place of
  /// one, if it may be the end of an array.
  void keeps(clang::Stmt **slot) {
    while (true) {
      auto *expression = llvm::dyn_cast_or_null<clang::Expr>(*slot);
      if (expression == nullptr || marks.seen(expression))
        return;
      if (llvm::isa<clang::ParenExpr, clang::FullExpr,
                    clang::MaterializeTemporaryExpr>(expression) ||
          (expression->isGLValue() && llvm::isa<clang::CastExpr>(expression))) {
        slot = &*expression->child_begin();
        continue;
      }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(expression);
          call != nullptr && call->isGLValue() && call->getNumArgs() == 1 &&
          (builtinCalled(*call) == clang::Builtin::BImove ||
           builtinCalled(*call) == clang::Builtin::BIforward)) {
        slot = &*std::next(expression->child_begin());
        continue;
      }
      const clang::QualType type = expression->getType();
      if (!type->isPointerType() || !type->getPointeeType()->isRecordType() ||
          type->getPointeeType()->isIncompleteType() ||
          !marks.places.mayEnd(*expression))
        return;
      kept.push_back(slot);
      return;
    }
  }

  /// What `statement` gives to a container, or to a function of the library
  /// that assigns a member of the program's.
  void findKept(clang::Stmt &statement) {
    if (auto *list =
            llvm::dyn_cast<clang::CXXStdInitializerListExpr>(&statement)) {
      auto *made = llvm::dyn_cast<clang::InitListExpr>(
          list->getSubExpr()->IgnoreParenImpCasts());
      if (const auto *lasting = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(
              list->getSubExpr()))
        made = llvm::dyn_cast<clang::InitListExpr>(
            lasting->getSubExpr()->IgnoreParenImpCasts());
      if (made != nullptr)
        for (clang::Stmt *&each : made->children())
          keeps(&each);
      return;
    }
    if (!llvm::isa<clang::CallExpr, clang::CXXConstructExpr>(statement))
      return;
    llvm::SmallVector<clang::Stmt **, 4> passed;
    for (clang::Stmt *&each : statement.children())
      passed.push_back(&each);
    const clang::FunctionDecl *callee = nullptr;
    // (The first is what is called, and then the object.)
    std::size_t first = 0;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement)) {
      callee = call->getDirectCallee();
      first = llvm::isa<clang::CXXOperatorCallExpr>(call) &&
                      llvm::isa_and_nonnull<clang::CXXMethodDecl>(callee)
                  ? 2
                  : 1;
    } else if (const auto *made =
                   llvm::dyn_cast<clang::CXXConstructExpr>(&statement)) {
      callee = made->getConstructor();
    }
    if (callee == nullptr || !isStandard(*callee) || passed.size() <= first)
      return;
    // `std::swap(h->p, end)`.
    const bool assigns = !llvm::isa<clang::CXXMethodDecl>(callee) &&
                         llvm::any_of(passed, [&](clang::Stmt **slot) {
                           const auto *place =
                               llvm::dyn_cast_or_null<clang::Expr>(*slot);
                           return place != nullptr && place->isLValue() &&
                                  place->getType()->isPointerType() &&
                                  !place->getType().isConstQualified() &&
                                  marks.places.declares(*place);
                         });
    for (std::size_t i = first; i < passed.size(); ++i)
      if (assigns ||
          PointerPlaces::keepsObject(llvm::cast<clang::Expr>(statement),
                                     static_cast<unsigned>(i - first)))
        keeps(passed[i]);
  }

  /// `place` is of the object that `pointer` points to.
  void leads(clang::Expr &place, const clang::Expr &pointer) {
    if (!llvm::isa<clang::CXXThisExpr>(pointer.IgnoreParenImpCasts()))
      references.push_back(&place);
  }

  /// Whether the index of `element`, of an array, is a constant inside it.
  [[nodiscard]] bool within(const clang::ArraySubscriptExpr &element) const {
    const clang::ConstantArrayType *array = marks.ast.getAsConstantArrayType(
        element.getBase()->IgnoreParenImpCasts()->getType());
    clang::Expr::EvalResult index;
    return array != nullptr && !element.getIdx()->isValueDependent() &&
           element.getIdx()->EvaluateAsInt(index, marks.ast) &&
           !index.Val.getInt().isNegative() &&
           index.Val.getInt().getLimitedValue() < array->getZExtSize();
  }

  /// The references that `statement` makes.
  void findReferences(clang::Stmt &statement) {
    const auto each = [&](clang::Stmt *child) {
      if (auto *bound = llvm::dyn_cast_or_null<clang::Expr>(child);
          bound != nullptr && bound->isGLValue())
        refers(bound);
    };
    if (auto *loop = llvm::dyn_cast<clang::CXXForRangeStmt>(&statement)) {
      looped.insert(loop->getLoopVariable());
      each(loop->getRangeInit());
      return;
    }
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement)) {
      for (clang::Decl *declaration : declared->decls())
        if (auto *variable = llvm::dyn_cast<clang::VarDecl>(declaration);
            variable != nullptr && variable->hasLocalStorage() &&
            variable->getType()->isReferenceType() &&
            !looped.contains(variable))
          each(variable->getInit());
      return;
    }
    // (A copy that the compiler makes reads the object where it stands.)
    const auto copies = [](const clang::FunctionDecl *callee) {
      const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(callee);
      const auto *constructor =
          llvm::dyn_cast_or_null<clang::CXXConstructorDecl>(callee);
      return method != nullptr && method->isTrivial() &&
             (method->isCopyAssignmentOperator() ||
              method->isMoveAssignmentOperator() ||
              (constructor != nullptr &&
               constructor->isCopyOrMoveConstructor()));
    };
    if (auto *call = llvm::dyn_cast<clang::CallExpr>(&statement)) {
      if (copies(call->getDirectCallee()) ||
          builtinCalled(*call) == clang::Builtin::BIaddressof ||
          builtinCalled(*call) == clang::Builtin::BI__addressof ||
          builtinCalled(*call) == clang::Builtin::BI__builtin_addressof)
        return;
      for (clang::Expr *argument : call->arguments())
        each(argument);
      auto *member =
          llvm::dyn_cast<clang::MemberExpr>(call->getCallee()->IgnoreParens());
      if (member != nullptr &&
          llvm::isa<clang::CXXMethodDecl>(member->getMemberDecl())) {
        if (member->isArrow())
          leads(*member, *member->getBase());
        else
          each(member->getBase());
      }
      return;
    }
    if (auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(&statement)) {
      if (!copies(made->getConstructor()))
        for (clang::Expr *argument : made->arguments())
          each(argument);
      return;
    }
    if (llvm::isa<clang::InitListExpr, clang::CXXParenListInitExpr,
                  clang::LambdaExpr, clang::ReturnStmt>(&statement))
      for (clang::Stmt *child : statement.children())
        each(child);
  }

  struct Step {
    clang::Stmt **slot = nullptr;
    /// The local it changes, which is in memory only if `given` has it.
    const clang::VarDecl *local = nullptr;
    /// What `TypeMarks::positionMember` says of the member it is stored in.
    std::uint64_t member = 0;
  };
  std::vector<Step> steps;
  /// The variables whose address the function takes.
  llvm::SmallPtrSet<const clang::ValueDecl *, 8> given;
  /// Amendment 49: the pointers that go where no declaration says that they
  /// may be positions.
  std::vector<Step> positions;

public:
  /// `slot`, which a constructor gives `field`.
  void stores(clang::Stmt *&slot, const clang::FieldDecl &field) {
    if (const std::optional<std::uint64_t> position =
            marks.positionField(&field))
      positions.push_back({.slot = &slot, .member = *position});
  }

private:
  /// Amendment 49: the value `statement` stores in a variable, through a
  /// pointer or in an element (a member's declaration is read where it is
  /// stored), and the arguments of a call that names no parameter for them.
  void findPositions(clang::Stmt &statement) {
    const auto note = [&](clang::Stmt *&slot,
                          const clang::VarDecl *local = nullptr,
                          std::optional<std::uint64_t> member = std::nullopt) {
      const auto *value = llvm::dyn_cast_or_null<clang::Expr>(slot);
      if (value != nullptr && value->isPRValue() &&
          value->getType()->isPointerType() &&
          (member || isPositionType(value->getType()->getPointeeType())))
        positions.push_back(
            {.slot = &slot, .local = local, .member = member.value_or(0)});
    };
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement)) {
      for (clang::Decl *each : declared->decls())
        if (auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
            variable != nullptr && variable->hasLocalStorage() &&
            variable->hasInit())
          note(*variable->getInitAddress(), variable);
      return;
    }
    if (const auto *assignment =
            llvm::dyn_cast<clang::BinaryOperator>(&statement);
        assignment != nullptr && assignment->getOpcode() == clang::BO_Assign) {
      const clang::Expr *place = assignment->getLHS()->IgnoreParens();
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(place);
      const auto *variable =
          named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                           : nullptr;
      // (A checked C++ unit has no annotations of its members.)
      const std::optional<std::uint64_t> position =
          marks.positionMember(*place);
      if (position || !llvm::isa<clang::MemberExpr>(place))
        note(*std::next(statement.child_begin()),
             variable != nullptr && variable->hasLocalStorage() ? variable
                                                                : nullptr,
             position);
      return;
    }
    // (`Range{data, data + size}`, for the same reason.)
    const auto *list = llvm::dyn_cast<clang::InitListExpr>(&statement);
    if (!marks.unit.fast && marks.ast.getLangOpts().CPlusPlus &&
        (llvm::isa<clang::CXXParenListInitExpr>(statement) ||
         (list != nullptr && list->isSemanticForm()))) {
      const clang::RecordDecl *record =
          llvm::cast<clang::Expr>(statement).getType()->getAsRecordDecl();
      if (record == nullptr || record->isUnion())
        return;
      const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(record);
      auto child = statement.child_begin();
      for (unsigned bases = cxx != nullptr ? cxx->getNumBases() : 0;
           bases != 0 && child != statement.child_end(); --bases)
        ++child;
      for (const clang::FieldDecl *field : record->fields()) {
        if (field->isUnnamedBitField())
          continue;
        if (child == statement.child_end())
          break;
        if (const std::optional<std::uint64_t> position =
                marks.positionField(field))
          note(*child, nullptr, position);
        ++child;
      }
      return;
    }
    const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement);
    if (call == nullptr || llvm::isa<clang::CXXOperatorCallExpr>(call))
      return;
    const clang::FunctionDecl *callee = call->getDirectCallee();
    const unsigned named = callee != nullptr ? callee->getNumParams() : 0;
    unsigned index = 0;
    // (The callee is the first child.)
    for (clang::Stmt *&child : llvm::drop_begin(statement.children())) {
      if (index >= named && index < call->getNumArgs())
        note(child);
      ++index;
    }
  }

  /// Whether `expression` moves a pointer it reads from memory (`s->p++`):
  /// the read is no expression of its own. So is a parameter's, whose value
  /// arrives with the call, and which `while (n--) sum += *p++;` reads
  /// nowhere else. (A local's value is followed from where it arrived, unless
  /// its address is taken: localIn.)
  static bool stepsInMemory(const clang::Expr &expression) {
    if (!expression.getType()->isPointerType() ||
        expression.getType()->isFunctionPointerType() ||
        expression.getType()->isVoidPointerType())
      return false;
    const clang::Expr *place = steppedPlace(expression);
    return place != nullptr && !place->getType()->isAtomicType();
  }

  /// What `p++`, `p -= n` or the like steps; null for anything else.
  static const clang::Expr *steppedPlace(const clang::Expr &expression) {
    if (const auto *unary =
            llvm::dyn_cast<clang::UnaryOperator>(expression.IgnoreParens()))
      return unary->isIncrementDecrementOp() ? unary->getSubExpr() : nullptr;
    const auto *compound = llvm::dyn_cast<clang::CompoundAssignOperator>(
        expression.IgnoreParens());
    return compound != nullptr ? compound->getLHS() : nullptr;
  }

  /// The local variable, not a parameter, that `expression` steps, if it
  /// steps one.
  static const clang::VarDecl *localIn(const clang::Expr &expression) {
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
        steppedPlace(expression)->IgnoreParens());
    const auto *variable =
        reference != nullptr
            ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl())
            : nullptr;
    return variable != nullptr && variable->hasLocalStorage() &&
                   !llvm::isa<clang::ParmVarDecl>(variable)
               ? variable
               : nullptr;
  }

  /// The subscript of the outermost array `element` is an element of:
  /// `m[i]` of `m[i][j]`.
  static const clang::Expr *wholeOf(const clang::Expr *element) {
    while (true) {
      const auto *subscript =
          llvm::dyn_cast<clang::ArraySubscriptExpr>(element);
      const auto *row = subscript != nullptr
                            ? llvm::dyn_cast<clang::ArraySubscriptExpr>(
                                  subscript->getBase()->IgnoreParenImpCasts())
                            : nullptr;
      if (row == nullptr || !row->getType()->isArrayType())
        return element;
      element = row;
    }
  }

  /// The `void *` arguments the call's row accesses: a parameter's, a
  /// member's and a function's result, whose bytes only the records bound. (A
  /// local's value keeps the guard it has.)
  void markVoids(const clang::CallExpr &call) {
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const VoidAccess access = voidAccess(call, i, marks.ast);
      const clang::Expr *argument = call.getArg(i)->IgnoreParenImpCasts();
      if (access == VoidAccess::None)
        continue;
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(argument);
          named != nullptr && !llvm::isa<clang::ParmVarDecl>(named->getDecl()))
        continue;
      for (const clang::Expr *at = call.getArg(i);;) {
        voidArguments[at] = access;
        const clang::Expr *inner = at;
        if (const auto *paren = llvm::dyn_cast<clang::ParenExpr>(at))
          inner = paren->getSubExpr();
        else if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(at))
          inner = cast->getSubExpr();
        if (inner == at)
          break;
        at = inner;
      }
    }
  }

  /// A pointer the function gets where `expression` is evaluated: read
  /// from a variable or from memory, a call's result, a variadic argument.
  /// A member function of a class of the library (`std::string::c_str`)
  /// returns memory of its object, which the library bounds (RFC 0045 §5):
  /// its result is not asked about (amendment 37).
  bool arrives(const clang::Expr &expression) const {
    if (!expression.isPRValue() || !expression.getType()->isPointerType())
      return false;
    const clang::Expr *inner = expression.IgnoreParens();
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(inner))
      return cast->getCastKind() == clang::CK_LValueToRValue;
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(inner);
        member != nullptr && member->getMethodDecl() != nullptr &&
        marks.ast.getSourceManager().isInSystemHeader(
            member->getMethodDecl()->getLocation()))
      return false;
    return llvm::isa<clang::CallExpr, clang::VAArgExpr>(inner);
  }

  /// Amendment 48: the type of the object behind a reference, or `this`,
  /// that `expression` in `parent` makes a pointer into (`&r`, `r.bytes`,
  /// `(char *)this`), which nothing else bounds: the object may be a
  /// caller's local in a plain frame, with no redzone after it.
  [[nodiscard]] clang::QualType objectOf(const clang::Expr &expression,
                                         const clang::Stmt &parent) const {
    const clang::Expr *inner = expression.IgnoreParens();
    if (!marks.ast.getLangOpts().CPlusPlus || !inner->isPRValue() ||
        !inner->getType()->isPointerType())
      return {};
    if (const auto *self = llvm::dyn_cast<clang::CXXThisExpr>(inner))
      return llvm::isa<clang::MemberExpr>(parent)
                 ? clang::QualType()
                 : self->getType()->getPointeeType();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(inner))
      return address->getOpcode() == clang::UO_AddrOf
                 ? referent(*address->getSubExpr())
                 : clang::QualType();
    const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(inner);
    return decay != nullptr &&
                   decay->getCastKind() == clang::CK_ArrayToPointerDecay
               ? referent(*decay->getSubExpr())
               : clang::QualType();
  }

  /// The type of the object the lvalue `at` is or is part of, when a
  /// reference or `this` leads to it; null for one a local or a global
  /// holds, and for one a pointer (its own arrival) or the library leads
  /// to (`v[0]`, whose elements the library's object holds).
  [[nodiscard]] clang::QualType referent(const clang::Expr &at,
                                         unsigned depth = 0) const {
    const clang::Expr *lvalue = at.IgnoreParenImpCasts();
    if (depth > 16)
      return {};
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(lvalue))
      return subscript->getBase()
                     ->IgnoreParenImpCasts()
                     ->getType()
                     ->isArrayType()
                 ? referent(*subscript->getBase(), depth + 1)
                 : clang::QualType();
    if (const auto *dereference = llvm::dyn_cast<clang::UnaryOperator>(lvalue))
      return dereference->getOpcode() == clang::UO_Deref
                 ? selfOf(*dereference->getSubExpr())
                 : clang::QualType();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(lvalue)) {
      if (const clang::QualType type = member->getMemberDecl()->getType();
          type->isReferenceType())
        return type.getNonReferenceType();
      return member->isArrow() ? selfOf(*member->getBase())
                               : referent(*member->getBase(), depth + 1);
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(lvalue)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (!call->isGLValue() ||
          (callee != nullptr && llvm::isa<clang::CXXMethodDecl>(callee) &&
           marks.ast.getSourceManager().isInSystemHeader(
               callee->getLocation())))
        return {};
      return call->getType();
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(lvalue);
    if (named == nullptr)
      return {};
    if (const auto *binding =
            llvm::dyn_cast<clang::BindingDecl>(named->getDecl()))
      return binding->getBinding() != nullptr
                 ? referent(*binding->getBinding(), depth + 1)
                 : clang::QualType();
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr)
      return {};
    // A lambda reads what it captured by reference as it reads one.
    if (!variable->getType()->isReferenceType())
      return named->refersToEnclosingVariableOrCapture() &&
                     capturedByReference(*variable)
                 ? variable->getType()
                 : clang::QualType();
    if (variable->hasLocalStorage() &&
        !llvm::isa<clang::ParmVarDecl>(variable) &&
        !named->refersToEnclosingVariableOrCapture())
      return variable->getInit() != nullptr
                 ? referent(*variable->getInit(), depth + 1)
                 : clang::QualType();
    return variable->getType().getNonReferenceType();
  }

  static clang::QualType selfOf(const clang::Expr &pointer) {
    const auto *self =
        llvm::dyn_cast<clang::CXXThisExpr>(pointer.IgnoreParenImpCasts());
    return self != nullptr ? self->getType()->getPointeeType()
                           : clang::QualType();
  }

  [[nodiscard]] bool capturedByReference(const clang::VarDecl &variable) const {
    return closure != nullptr &&
           llvm::any_of(closure->captures(), [&](const auto &capture) {
             return capture.capturesVariable() &&
                    capture.getCapturedVar() == &variable &&
                    capture.getCaptureKind() == clang::LCK_ByRef;
           });
  }

  /// Amendment 29: the bytes of the array `expression` converts to a
  /// pointer, when they are fewer than what the records would give: a
  /// member of a struct or class that its struct may not extend (not a
  /// trailing array Clang takes as flexible), or a row of an array.
  [[nodiscard]] std::optional<std::uint64_t>
  extentOf(const clang::Expr &expression) const {
    // `&s->x`: a member that is a scalar, a pointer or an array.
    if (const auto *address =
            llvm::dyn_cast<clang::UnaryOperator>(expression.IgnoreParens());
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(
          address->getSubExpr()->IgnoreParens());
      const clang::QualType type =
          member != nullptr ? member->getType() : clang::QualType();
      if (member == nullptr || type->isDependentType() ||
          !(type->isScalarType() || type->isConstantArrayType()) ||
          !memberBounded(*member))
        return std::nullopt;
      const auto bytes = static_cast<std::uint64_t>(
          marks.ast.getTypeSizeInChars(type).getQuantity());
      return bytes != 0 ? std::optional<std::uint64_t>(bytes) : std::nullopt;
    }
    const auto *decay =
        llvm::dyn_cast<clang::ImplicitCastExpr>(expression.IgnoreParens());
    if (decay == nullptr ||
        decay->getCastKind() != clang::CK_ArrayToPointerDecay)
      return std::nullopt;
    const clang::Expr *array = decay->getSubExpr()->IgnoreParens();
    const auto *constant = marks.ast.getAsConstantArrayType(array->getType());
    // (An array of no elements in the middle of an object has none.)
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(array);
        member != nullptr && !array->getType()->isDependentType() &&
        (constant != nullptr ? constant->getSize() == 0
                             : array->getType()->isIncompleteArrayType()))
      return !member->isArrow() && memberBounded(*member)
                 ? std::optional<std::uint64_t>(0)
                 : std::nullopt;
    if (constant == nullptr || array->getType()->isDependentType() ||
        constant->getSize() == 0)
      return std::nullopt;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(array)) {
      if (!memberBounded(*member))
        return std::nullopt;
    } else if (!llvm::isa<clang::ArraySubscriptExpr>(array) ||
               libraryRows.contains(array)) {
      return std::nullopt;
    }
    return static_cast<std::uint64_t>(
        marks.ast.getTypeSizeInChars(constant).getQuantity());
  }

  /// Whether `decay`, an array the function indexes where it names it, is
  /// one Clang's `array-bounds` does not check, as it may be flexible, and
  /// its struct may not extend.
  [[nodiscard]] bool comparedElsewhere(const clang::Expr &decay) const {
    const auto *cast =
        llvm::dyn_cast<clang::ImplicitCastExpr>(decay.IgnoreParens());
    const auto *member =
        cast != nullptr && cast->getCastKind() == clang::CK_ArrayToPointerDecay
            ? llvm::dyn_cast<clang::MemberExpr>(
                  cast->getSubExpr()->IgnoreParens())
            : nullptr;
    return member != nullptr &&
           member->isFlexibleArrayMemberLike(
               marks.ast, marks.ast.getLangOpts().getStrictFlexArraysLevel(),
               false) &&
           memberBounded(*member);
  }

  /// Whether `member` is a field of a struct or class (not a union's, not
  /// a bit-field) that its struct may not extend: not a trailing array of
  /// at most one element (RFC 0042 amendment 15), or one in a struct that
  /// is itself followed by something.
  [[nodiscard]] bool memberBounded(const clang::MemberExpr &member) const {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member.getMemberDecl());
    if (field == nullptr || field->getParent()->isUnion() ||
        field->isBitField())
      return false;
    return !member.isFlexibleArrayMemberLike(
               marks.ast,
               clang::LangOptions::StrictFlexArraysLevelKind::
                   OneZeroOrIncomplete,
               true) ||
           (member.isArrow() ? extended(*member.getBase())
                             : followed(*member.getBase()));
  }

  /// Whether `base`, converted from a derived class to a base of it (`p->m`
  /// of an inherited member), is followed by members of the derived class.
  [[nodiscard]] static bool extended(const clang::Expr &base) {
    const auto *cast = llvm::dyn_cast<clang::CastExpr>(base.IgnoreParens());
    if (cast == nullptr ||
        (cast->getCastKind() != clang::CK_DerivedToBase &&
         cast->getCastKind() != clang::CK_UncheckedDerivedToBase))
      return false;
    const clang::QualType from = cast->getSubExpr()->getType();
    const clang::CXXRecordDecl *derived = from->isPointerType()
                                              ? from->getPointeeCXXRecordDecl()
                                              : from->getAsCXXRecordDecl();
    return (derived != nullptr && !derived->field_empty()) ||
           extended(*cast->getSubExpr());
  }

  /// Whether the struct `lvalue` names is part of an object that goes on
  /// after it, so that its last member ends where it says: a member that is
  /// not its struct's last, an element of an array, a base of a class with
  /// members of its own.
  [[nodiscard]] static bool followed(const clang::Expr &lvalue) {
    const clang::Expr *at = lvalue.IgnoreParens();
    while (true) {
      if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(at)) {
        if (extended(*cast))
          return true;
        if (!cast->isGLValue())
          return false;
        at = cast->getSubExpr()->IgnoreParens();
        continue;
      }
      if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(at))
        return subscript->getBase()
            ->IgnoreParenImpCasts()
            ->getType()
            ->isConstantArrayType();
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(at);
      const auto *field =
          member != nullptr
              ? llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl())
              : nullptr;
      if (field == nullptr)
        return false;
      if (!field->getParent()->isUnion() &&
          field->getFieldIndex() + 1 != field->getParent()->getNumFields())
        return true;
      if (member->isArrow())
        return false;
      at = member->getBase()->IgnoreParens();
    }
  }

  TypeMarks &marks;
  /// The lambda whose body is read, if it is one.
  const clang::CXXRecordDecl *closure;
  llvm::SmallPtrSet<const clang::Expr *, 4> tailCalls;
  /// The elements whose address is taken, by the subscript of the whole
  /// array they are in, and the rows a library call is passed.
  llvm::SmallPtrSet<const clang::Expr *, 8> addressed;
  llvm::SmallPtrSet<const clang::Expr *, 4> libraryRows;
  llvm::DenseMap<const clang::Expr *, VoidAccess> voidArguments;
};

} // namespace

namespace {

/// RFC 0054 amendment 32: the locals of a function that only pass a block on
/// (`char *p = malloc(n); if (!p) die(); return p;` in a function that returns
/// a `void *`): nothing is read or written through them, so that the block is
/// of no type yet.
class PassedOn final : public OwnCodeVisitor<PassedOn> {
public:
  explicit PassedOn(clang::ASTContext &ast) : ast(ast) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
    if (const clang::VarDecl *variable = pointerLocal(*reference))
      ++locals[variable].uses;
    return true;
  }
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (candidate(*variable) && variable->hasInit())
      given(*variable, *variable->getInit());
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->getOpcode() == clang::BO_Assign) {
      if (const auto *reference =
              llvm::dyn_cast<clang::DeclRefExpr>(op->getLHS()->IgnoreParens()))
        if (const clang::VarDecl *variable = pointerLocal(*reference)) {
          ++locals[variable].harmless;
          given(*variable, *op->getRHS());
        }
    } else if (op->isLogicalOp()) {
      harmless(op->getLHS());
      harmless(op->getRHS());
    } else if (op->isEqualityOp()) {
      if (null(*op->getRHS()))
        harmless(op->getLHS());
      if (null(*op->getLHS()))
        harmless(op->getRHS());
    }
    return true;
  }
  bool VisitUnaryOperator(clang::UnaryOperator *op) {
    if (op->getOpcode() == clang::UO_LNot)
      harmless(op->getSubExpr());
    return true;
  }
  bool VisitIfStmt(clang::IfStmt *branch) {
    if (branch->getCond() != nullptr)
      harmless(branch->getCond());
    return true;
  }
  bool VisitReturnStmt(clang::ReturnStmt *exit) {
    if (exit->getRetValue() != nullptr &&
        exit->getRetValue()->getType()->isVoidPointerType())
      harmless(exit->getRetValue());
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    // (What Darwin's `memset`, a macro, asks of its argument.)
    if (const unsigned builtin = callee != nullptr ? builtinOf(*callee) : 0;
        (builtin == clang::Builtin::BI__builtin_object_size ||
         builtin == clang::Builtin::BI__builtin_dynamic_object_size) &&
        call->getNumArgs() > 0)
      harmless(call->getArg(0));
    const auto match = callee != nullptr && callee->getIdentifier() != nullptr
                           ? libraryRowOf(*callee, call->getNumArgs())
                           : std::nullopt;
    if (!match || match->entry == nullptr)
      return true;
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      const int row = match->rowArgument(i);
      if (row < 0 ||
          static_cast<std::size_t>(row) >= match->entry->params.size())
        continue;
      const core::LibraryParam &parameter =
          match->entry->params[static_cast<std::size_t>(row)];
      if (parameter.effect == core::LibraryParam::Effect::Release ||
          (match->entry->fills &&
           match->entry->firstWritten() == static_cast<unsigned>(row) &&
           zeroes(*call, *match, ast)))
        harmless(call->getArg(i));
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  /// Whether every byte that `call` writes is zero.
  static bool zeroes(const clang::CallExpr &call,
                     const core::LibraryMatch &match,
                     const clang::ASTContext &ast) {
    core::LibTerm::Values values;
    values.argument = [&](unsigned i) -> std::optional<std::int64_t> {
      const int at = match.callArgument(i);
      clang::Expr::EvalResult result;
      if (at >= 0 && static_cast<unsigned>(at) < call.getNumArgs())
        if (const clang::Expr *value = call.getArg(static_cast<unsigned>(at));
            !value->isValueDependent() && value->EvaluateAsInt(result, ast))
          return result.Val.getInt().tryExtValue();
      return std::nullopt;
    };
    return match.entry->fills && match.entry->fills->evaluate(values) == 0;
  }

  /// The locals that pass a block on, and the conversions that give them one.
  void results(llvm::DenseSet<const clang::VarDecl *> &passed,
               std::vector<clang::CastExpr *> &gives) const {
    for (const auto &[variable, local] : locals)
      if (local.uses == local.harmless && !local.other &&
          !local.gives.empty()) {
        passed.insert(variable);
        gives.insert(gives.end(), local.gives.begin(), local.gives.end());
      }
  }

private:
  struct Local {
    unsigned uses = 0;
    unsigned harmless = 0;
    bool other = false;
    std::vector<clang::CastExpr *> gives;
  };
  clang::ASTContext &ast;
  llvm::DenseMap<const clang::VarDecl *, Local> locals;

  [[nodiscard]] static bool candidate(const clang::VarDecl &variable) {
    return variable.hasLocalStorage() &&
           !llvm::isa<clang::ParmVarDecl>(variable) &&
           variable.getType()->isPointerType() &&
           variable.getType()->getPointeeType()->isIntegerType();
  }
  [[nodiscard]] static const clang::VarDecl *
  pointerLocal(const clang::DeclRefExpr &reference) {
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(reference.getDecl());
    return variable != nullptr && candidate(*variable) ? variable : nullptr;
  }
  [[nodiscard]] bool null(const clang::Expr &value) const {
    return value.isNullPointerConstant(
               ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
           clang::Expr::NPCK_NotNull;
  }
  void harmless(const clang::Expr *value) {
    if (const auto *reference =
            llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts()))
      if (const clang::VarDecl *variable = pointerLocal(*reference))
        ++locals[variable].harmless;
  }
  void given(const clang::VarDecl &variable, clang::Expr &value) {
    if (null(value))
      return;
    auto *cast = llvm::dyn_cast<clang::CastExpr>(value.IgnoreParens());
    if (cast != nullptr && cast->getCastKind() == clang::CK_BitCast &&
        cast->getSubExpr()->getType()->isVoidPointerType())
      locals[&variable].gives.push_back(cast);
    else
      locals[&variable].other = true;
  }
};

} // namespace

/// RFC 0054 amendment 40: whether a struct that the unit has defined by now
/// begins with a `type`, which holds no array that runs on.
static bool beginsOthers(clang::QualType type, const clang::ASTContext &ast) {
  const clang::RecordDecl *part = completeRecord(type);
  if (part == nullptr || part->isUnion())
    return false;
  const clang::FieldDecl *last = nullptr;
  for (const clang::FieldDecl *field : part->fields())
    last = field;
  if (last == nullptr || last->getType()->isArrayType())
    return false;
  return llvm::any_of(
      ast.getTranslationUnitDecl()->decls(), [&](const clang::Decl *each) {
        const auto *record = llvm::dyn_cast<clang::RecordDecl>(each);
        return record != nullptr && record != part &&
               record->isCompleteDefinition() &&
               beginsWith(ast.getCanonicalTagType(record), type);
      });
}

namespace {

/// RFC 0054 amendment 40: the conversions, in a function of C, of a new block
/// (`malloc(size)`, `reallocate(NULL, 0, size)`) to a struct that others begin
/// with, where the size says nothing of that struct and the function takes the
/// block for one object.
class Begun final : public CodeVisitor<Begun> {
public:
  explicit Begun(const clang::ASTContext &ast) : ast(ast) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitVarDecl(clang::VarDecl *variable) {
    given(*variable, variable->getInit());
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    const clang::Expr *left = op->getLHS()->IgnoreParenImpCasts();
    if (op->getOpcode() == clang::BO_Assign) {
      const clang::VarDecl *variable = variableOf(*left);
      if (variable != nullptr)
        given(*variable, op->getRHS());
      else
        candidate(op->getRHS(), nullptr);
    } else if (op->isAdditiveOp() || op->isCompoundAssignmentOp()) {
      stepped.insert(variableOf(*left));
      stepped.insert(variableOf(*op->getRHS()->IgnoreParenImpCasts()));
    }
    return true;
  }
  bool VisitUnaryOperator(clang::UnaryOperator *op) {
    if (op->isIncrementDecrementOp())
      stepped.insert(variableOf(*op->getSubExpr()->IgnoreParens()));
    return true;
  }
  bool VisitArraySubscriptExpr(clang::ArraySubscriptExpr *element) {
    stepped.insert(variableOf(*element->getBase()->IgnoreParenImpCasts()));
    return true;
  }
  bool VisitReturnStmt(clang::ReturnStmt *statement) {
    candidate(statement->getRetValue(), nullptr);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  /// Those conversions, each once.
  [[nodiscard]] std::vector<clang::CastExpr *> results() const {
    std::vector<clang::CastExpr *> out;
    for (const auto &[cast, variable] : candidates)
      if ((variable == nullptr || !stepped.contains(variable)) &&
          fresh(*cast->getSubExpr(), cast->getType()->getPointeeType()))
        out.push_back(cast);
    return out;
  }

private:
  const clang::ASTContext &ast;
  std::vector<std::pair<clang::CastExpr *, const clang::VarDecl *>> candidates;
  llvm::SmallPtrSet<const clang::VarDecl *, 8> stepped;
  /// What each local is given; null once it is given more than one value.
  llvm::DenseMap<const clang::VarDecl *, const clang::Expr *> values;

  [[nodiscard]] static const clang::VarDecl *
  variableOf(const clang::Expr &expression) {
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(&expression);
    return reference != nullptr
               ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl())
               : nullptr;
  }
  void given(const clang::VarDecl &variable, clang::Expr *value) {
    if (value == nullptr)
      return;
    if (const auto [known, first] = values.try_emplace(&variable, value);
        !first)
      known->second = nullptr;
    candidate(value, &variable);
  }
  void candidate(clang::Expr *value, const clang::VarDecl *variable) {
    auto *cast = value != nullptr
                     ? llvm::dyn_cast<clang::CastExpr>(value->IgnoreParens())
                     : nullptr;
    if (cast != nullptr && cast->getCastKind() == clang::CK_BitCast &&
        cast->getType()->isPointerType() &&
        cast->getSubExpr()->getType()->isVoidPointerType() &&
        beginsOthers(cast->getType()->getPointeeType(), ast))
      candidates.emplace_back(cast, variable);
  }

  /// Whether `value` may be a new block of a size that says nothing of `type`:
  /// the result of a call that is given one (and is no `realloc`).
  [[nodiscard]] bool fresh(const clang::Expr &value,
                           clang::QualType type) const {
    const clang::Expr *at = value.IgnoreParenImpCasts();
    if (const clang::VarDecl *variable = variableOf(*at)) {
      const auto known = values.find(variable);
      at = known != values.end() && known->second != nullptr &&
                   variable->hasLocalStorage()
               ? known->second->IgnoreParenCasts()
               : nullptr;
    }
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(at);
    if (call == nullptr || call->getDirectCallee() == nullptr)
      return false;
    const bool library = allocationCall(*call);
    bool sized = false;
    for (const clang::Expr *argument : call->arguments()) {
      if (argument->getType()->isIntegerType()) {
        sized = sized || !argument->isEvaluatable(ast);
        if (names(*argument, type, true))
          return false;
      } else if (library && argument->getType()->isPointerType()) {
        return false;
      }
    }
    return sized;
  }
  /// Whether `size` is written with a `sizeof`; one that a local holds, of
  /// `type`.
  [[nodiscard]] bool names(const clang::Expr &size, clang::QualType type,
                           bool any) const {
    if (const auto *trait =
            llvm::dyn_cast<clang::UnaryExprOrTypeTraitExpr>(&size))
      return any || clang::ASTContext::hasSameUnqualifiedType(
                        trait->getTypeOfArgument(), type);
    if (const clang::VarDecl *variable = variableOf(size); any && variable) {
      const auto known = values.find(variable);
      return known != values.end() && known->second != nullptr &&
             names(*known->second, type, false);
    }
    return llvm::any_of(size.children(), [&](const clang::Stmt *each) {
      const auto *part = llvm::dyn_cast_or_null<clang::Expr>(each);
      return part != nullptr && names(*part, type, any);
    });
  }
};

/// RFC 0054 amendment 32: marks what a safe function says of memory that has
/// no type yet: a pointer to a type that becomes a `void *`, and the bytes a
/// library call writes through one.
class UntypedMemory final : public OwnCodeVisitor<UntypedMemory> {
public:
  UntypedMemory(TypeMarks &marks, const clang::ASTContext &ast,
                const llvm::DenseSet<const clang::VarDecl *> &passed)
      : marks(marks), ast(ast), passed(passed) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseVarDecl(clang::VarDecl *variable) {
    return variable->hasGlobalStorage() ||
           clang::RecursiveASTVisitor<UntypedMemory>::TraverseVarDecl(variable);
  }
  static bool TraverseConstantExpr(clang::ConstantExpr *) { return true; }
  static bool
  TraverseUnaryExprOrTypeTraitExpr(clang::UnaryExprOrTypeTraitExpr *) {
    return true;
  }
  bool TraverseCallExpr(clang::CallExpr *call) {
    switch (builtinCalled(*call)) {
    case clang::Builtin::BI__builtin_object_size:
    case clang::Builtin::BI__builtin_dynamic_object_size:
    case clang::Builtin::BI__builtin_constant_p:
      return true;
    default:
      return clang::RecursiveASTVisitor<UntypedMemory>::TraverseCallExpr(call);
    }
  }
  bool VisitCompoundStmt(clang::CompoundStmt *block) {
    for (const clang::Stmt *each : block->body())
      dropped(each);
    return true;
  }
  bool VisitIfStmt(clang::IfStmt *branch) {
    dropped(branch->getThen());
    dropped(branch->getElse());
    return true;
  }
  bool VisitForStmt(clang::ForStmt *loop) {
    dropped(loop->getBody());
    return true;
  }
  bool VisitWhileStmt(clang::WhileStmt *loop) {
    dropped(loop->getBody());
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr || callee->getIdentifier() == nullptr)
      return true;
    const auto match = libraryRowOf(*callee, call->getNumArgs());
    if (!match || match->entry == nullptr || programDefines(*callee, ast))
      return true;
    // What the C library is lent for the call, and does not give back.
    if (!call->getType()->isPointerType() || unused.contains(call))
      for (const clang::Expr *argument : call->arguments())
        for (const clang::Expr *at = argument->IgnoreParens();;) {
          const auto *cast = llvm::dyn_cast<clang::CastExpr>(at);
          if (cast == nullptr)
            break;
          lent.insert(cast);
          at = cast->getSubExpr()->IgnoreParens();
        }
    for (unsigned i = 0; i < call->getNumArgs(); ++i)
      writes(*call, *match, i);
    return true;
  }
  /// Amendment 33: `container_of` from a character, which may be text in a
  /// block that nothing gave a type (`strdup`'s, in a checked build).
  bool VisitBinaryOperator(clang::BinaryOperator *minus) {
    if (minus->getOpcode() != clang::BO_Sub ||
        !llvm::isa<clang::OffsetOfExpr>(minus->getRHS()->IgnoreParenImpCasts()))
      return true;
    const clang::Expr *pointer = written(minus->getLHS());
    while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(pointer))
      pointer = written(cast->getSubExpr());
    const clang::QualType type = pointer->getType()->getPointeeType();
    if (!type.isNull() && type->isAnyCharacterType() && !named(*pointer))
      marks.memory(&*minus->child_begin(), SafeUnit::Memory::Kind::Opens, type);
    return true;
  }
  bool VisitCastExpr(clang::CastExpr *cast) {
    if (cast->getCastKind() != clang::CK_BitCast ||
        !cast->getType()->isVoidPointerType() || marks.seen(cast) ||
        lent.contains(cast))
      return true;
    const clang::Expr *pointer = cast->getSubExpr();
    if (!pointer->isPRValue())
      return true;
    const clang::QualType type = pointer->getType()->getPointeeType();
    if (type.isNull() || !type->isObjectType() || type->isIncompleteType() ||
        type->isDependentType() || type->isVoidType() || named(*pointer))
      return true;
    marks.memory(*cast, SafeUnit::Memory::Kind::Opens, type);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  TypeMarks &marks;
  const clang::ASTContext &ast;
  const llvm::DenseSet<const clang::VarDecl *> &passed;
  /// The calls whose results the function drops, and the conversions of what
  /// is lent to the C library.
  llvm::SmallPtrSet<const clang::Expr *, 16> unused;
  llvm::SmallPtrSet<const clang::Expr *, 16> lent;

  void dropped(const clang::Stmt *statement) {
    if (const auto *value = llvm::dyn_cast_or_null<clang::Expr>(statement))
      unused.insert(value->IgnoreParenCasts());
  }

  /// Whether `pointer` is to an object the function names, or a local that
  /// passes a block on.
  [[nodiscard]] bool named(const clang::Expr &pointer) const {
    const clang::Expr *at = written(&pointer)->IgnoreParenCasts();
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(at))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(reference->getDecl()))
        return variable->getType()->isArrayType() || passed.contains(variable);
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(at);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      at = address->getSubExpr()->IgnoreParens();
    else if (!at->getType()->isArrayType())
      return false;
    while (true) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at);
          member != nullptr && !member->isArrow())
        at = member->getBase()->IgnoreParens();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(at);
               element != nullptr && element->getBase()
                                         ->IgnoreParenImpCasts()
                                         ->getType()
                                         ->isArrayType())
        at = element->getBase()->IgnoreParenImpCasts();
      else
        return llvm::isa<clang::DeclRefExpr, clang::StringLiteral,
                         clang::CompoundLiteralExpr>(at);
    }
  }

  /// `argument` as the program wrote it, without the marks around it.
  [[nodiscard]] const clang::Expr *written(const clang::Expr *argument) const {
    while (true) {
      argument = argument->IgnoreParenImpCasts();
      const auto *mark = llvm::dyn_cast<clang::CallExpr>(argument);
      if (mark == nullptr || !marks.seen(mark) || mark->getNumArgs() == 0)
        return argument;
      argument = mark->getArg(0);
    }
  }

  void writes(clang::CallExpr &call, const core::LibraryMatch &match,
              unsigned argument) {
    const VoidAccess access = voidAccess(call, argument, ast);
    const int row = match.rowArgument(argument);
    if (access == VoidAccess::None || row < 0 ||
        !written(call.getArg(argument))->getType()->isVoidPointerType())
      return;
    using Kind = SafeUnit::Memory::Kind;
    const core::LibraryEntry &entry = *match.entry;
    const bool first = entry.firstWritten() == static_cast<unsigned>(row);
    clang::Stmt **slot = &*std::next(call.child_begin(), argument + 1);
    if (access == VoidAccess::Read) {
      if (first && entry.fills)
        marks.memory(slot, Kind::Zeroes, {});
      return;
    }
    if (first && entry.permutes) {
      marks.memory(slot, Kind::Permutes, {});
      return;
    }
    const int from =
        first && entry.copies ? match.callArgument(*entry.copies) : -1;
    if (from < 0 || static_cast<unsigned>(from) >= call.getNumArgs()) {
      marks.memory(slot, Kind::Text, {});
      return;
    }
    const clang::QualType source =
        written(call.getArg(static_cast<unsigned>(from)))->getType();
    marks.memory(slot, Kind::Copies,
                 source->isPointerType() ? source->getPointeeType() : source);
  }
};

} // namespace

void TypeMarks::memory(clang::CastExpr &cast, SafeUnit::Memory::Kind kind,
                       clang::QualType type) {
  clang::Expr *original = cast.getSubExpr();
  clang::Expr *said = wrap(MemoryMarker, original, unit.memory.size());
  unit.memory.push_back(
      {.kind = kind,
       .layout = type.isNull() ? std::string() : layouts.layoutOf(type)});
  // (C has no function the compiler evaluates.)
  add(&cast, original,
      ast.getLangOpts().CPlusPlus ? unlessConstant(original, said) : said);
}

void TypeMarks::memory(clang::Stmt **slot, SafeUnit::Memory::Kind kind,
                       clang::QualType type) {
  auto *original = llvm::cast<clang::Expr>(*slot);
  unit.textLayout = layouts.layoutOf(ast.CharTy);
  clang::Expr *said =
      call(MemoryMarker, original, unit.memory.size(), original->getExprLoc());
  unit.memory.push_back(
      {.kind = kind,
       .layout = type.isNull() ? std::string() : layouts.layoutOf(type)});
  if (ast.getLangOpts().CPlusPlus)
    said = unlessConstant(original, said);
  rewrites.push_back({.node = nullptr,
                      .original = original,
                      .replacement = said,
                      .slot = slot});
  rewrites.back().apply();
}

bool TypeMarks::seen(const clang::Expr *node) const {
  return rewritten.contains(node);
}

void TypeMarks::add(clang::Expr *node, clang::Expr *original,
                    clang::Expr *replacement) {
  rewritten.insert(node);
  rewrites.push_back(
      {.node = node, .original = original, .replacement = replacement});
  rewrites.back().apply();
}

void TypeMarks::mark(clang::FunctionDecl &function) {
  if (!function.doesThisDeclarationHaveABody() ||
      function.isDependentContext() || function.getBody() == nullptr ||
      !marked.insert(&function).second)
    return;
  // Amendment 32: what only passes a block on gives it no type.
  llvm::DenseSet<const clang::VarDecl *> passed;
  std::vector<clang::CastExpr *> gives;
  if (function.getReturnType()->isVoidPointerType()) {
    PassedOn blocks(ast);
    blocks.TraverseStmt(function.getBody());
    blocks.results(passed, gives);
  }
  passing.insert(gives.begin(), gives.end());
  std::vector<clang::CastExpr *> begun;
  if (!ast.getLangOpts().CPlusPlus) {
    Begun blocks(ast);
    blocks.TraverseStmt(function.getBody());
    begun = blocks.results();
    beginning.insert(begun.begin(), begun.end());
  }
  // (Before the marks, so that each use has its own.)
  if (!ast.getLangOpts().CPlusPlus) {
    MemberNames names(ast);
    names.TraverseStmt(function.getBody());
    if (const llvm::DenseSet<const clang::VarDecl *> named = names.results();
        !named.empty())
      memberNames(function, named);
  }
  // Amendment 372: how the program writes it, before the marks.
  struct Emptied {
    Drain drain;
    clang::Stmt **slot;
    std::string member;
  };
  std::vector<Emptied> emptied;
  for (const Drain &drain : drainsIn(*function.getBody(), ast)) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): in the unit's AST
    auto *holder = const_cast<clang::Stmt *>(drain.holder);
    for (clang::Stmt *&child : holder->children())
      if (child == drain.condition) {
        std::string member;
        llvm::raw_string_ostream stream(member);
        drain.object->IgnoreParenImpCasts()->printPretty(
            stream, nullptr, ast.getPrintingPolicy());
        stream << (drain.object->getType()->isPointerType() ? "->" : ".")
               << drain.field->getName();
        emptied.push_back(
            {.drain = drain, .slot = &child, .member = std::move(member)});
      }
  }
  Marker visitor(*this, ast, function.getBody());
  visitor.TraverseStmt(function.getBody());
  // A constructor's member initializers are its code too.
  if (const auto *constructor =
          llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
    for (const clang::CXXCtorInitializer *initializer : constructor->inits())
      if (initializer->getInit() != nullptr)
        visitor.TraverseStmt(initializer->getInit());
  // RFC 0056 §2: after the checked forms, which read the code as it was
  // written: the pointers the function reads.
  if (unit.foundBounds || (unit.fast && ast.getLangOpts().CPlusPlus))
    arrivalsOf(function);
  // (Around what those marks made.)
  for (clang::CastExpr *cast : gives)
    if (allocationCall(*cast->getSubExpr()))
      memory(*cast, SafeUnit::Memory::Kind::Untyped, {});
  for (clang::CastExpr *cast : begun)
    if (allocationCall(*cast->getSubExpr()))
      memory(*cast, SafeUnit::Memory::Kind::Begins,
             cast->getType()->getPointeeType());
  UntypedMemory(*this, ast, passed).TraverseStmt(function.getBody());
  if (!ast.getLangOpts().CPlusPlus) {
    if (startsThread(*function.getBody()))
      parts(*function.getBody());
    globals(*function.getBody());
  }
  // (Last: nothing else is to be marked in what this adds.)
  for (Emptied &each : emptied)
    drains(each.drain, *each.slot, std::move(each.member));
}

/// `path`, the address of a member of a tagged union by the names of members
/// (`&v->as.list`), as if it stood at `at`: what fails there is told there.
static clang::Expr *pathAt(clang::ASTContext &ast, clang::Expr *path,
                           clang::SourceLocation at) {
  if (auto *paren = llvm::dyn_cast<clang::ParenExpr>(path))
    return pathAt(ast, paren->getSubExpr(), at);
  if (const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(path))
    return clang::DeclRefExpr::Create(
        ast, clang::NestedNameSpecifierLoc(), clang::SourceLocation(),
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<clang::ValueDecl *>(use->getDecl()),
        /*RefersToEnclosingVariableOrCapture=*/false, at, use->getType(),
        use->getValueKind());
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(path)) {
    auto *copy = clang::MemberExpr::CreateImplicit(
        ast, pathAt(ast, member->getBase(), at), member->isArrow(),
        member->getMemberDecl(), member->getType(), member->getValueKind(),
        member->getObjectKind());
    copy->setMemberLoc(at);
    return copy;
  }
  if (auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(path))
    return clang::ImplicitCastExpr::Create(
        ast, cast->getType(), cast->getCastKind(),
        pathAt(ast, cast->getSubExpr(), at), /*BasePath=*/nullptr,
        cast->getValueKind(), cast->getFPFeatures());
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(path);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf)
    return clang::UnaryOperator::Create(
        ast, pathAt(ast, address->getSubExpr(), at), clang::UO_AddrOf,
        address->getType(), address->getValueKind(), address->getObjectKind(),
        at, /*CanOverflow=*/false, clang::FPOptionsOverride());
  return path;
}

/// Amendment 50: `l->n`, for `struct list *l = &v->as.list;`, is `(&v->as.list)
/// ->n`, which compares the tag again.
void TypeMarks::memberNames(
    clang::FunctionDecl &function,
    const llvm::DenseSet<const clang::VarDecl *> &locals) {
  std::vector<std::pair<clang::Stmt **, clang::Expr *>> slots;
  llvm::DenseSet<const clang::Stmt *> visited;
  const auto collect = [&](clang::Stmt *statement, const auto &self) -> void {
    if (statement == nullptr || !visited.insert(statement).second)
      return;
    for (clang::Stmt *&child : statement->children()) {
      const auto *cast = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(child);
      const auto *use =
          cast == nullptr || cast->getCastKind() != clang::CK_LValueToRValue
              ? nullptr
              : llvm::dyn_cast<clang::DeclRefExpr>(
                    cast->getSubExpr()->IgnoreParens());
      const auto *local = use == nullptr
                              ? nullptr
                              : llvm::dyn_cast<clang::VarDecl>(use->getDecl());
      if (local != nullptr && locals.contains(local))
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        slots.emplace_back(&child, const_cast<clang::Expr *>(local->getInit()));
      else
        self(child, self);
    }
  };
  collect(function.getBody(), collect);
  for (const auto &[slot, path] : slots) {
    rewrites.push_back(
        {.node = nullptr,
         .original = llvm::cast<clang::Expr>(*slot),
         .replacement = pathAt(ast, path, (*slot)->getBeginLoc()),
         .slot = slot});
    rewrites.back().apply();
  }
}

/// RFC 0056 amendment 75, in a checked C++ unit: `end_(data + size)`. What a
/// member is given is no child of any statement, which a mark replaces: it is
/// put in parentheses.
static void storedByInitializers(Arrivals &arrivals,
                                 clang::CXXConstructorDecl &constructor) {
  clang::ASTContext &ast = constructor.getASTContext();
  llvm::SmallVector<clang::CXXCtorInitializer *, 8> all;
  bool changed = false;
  for (clang::CXXCtorInitializer *each : constructor.inits()) {
    all.push_back(each);
    clang::Expr *value =
        each->isMemberInitializer() ? each->getInit() : nullptr;
    if (value == nullptr || !value->isPRValue() ||
        !value->getType()->isPointerType() || !each->isWritten() ||
        value->getBeginLoc().isInvalid())
      continue;
    const auto *list = llvm::dyn_cast<clang::InitListExpr>(value);
    if (list != nullptr && list->getNumInits() != 1)
      continue;
    if (list == nullptr) {
      auto *inner = new (ast)
          clang::ParenExpr(value->getBeginLoc(), value->getEndLoc(), value);
      auto *made = new (ast) clang::CXXCtorInitializer(
          ast, each->getMember(), each->getMemberLocation(),
          each->getLParenLoc(), inner, each->getRParenLoc());
      made->setSourceOrder(each->getSourceOrder());
      all.back() = made;
      changed = true;
      value = inner;
    }
    arrivals.stores(*value->child_begin(), *each->getMember());
  }
  if (!changed)
    return;
  auto **kept = new (ast) clang::CXXCtorInitializer *[all.size()];
  llvm::copy(all, kept);
  constructor.setCtorInitializers(kept);
}

void TypeMarks::arrivalsOf(clang::FunctionDecl &function) {
  const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
  Arrivals arrivals(*this, method != nullptr && method->getParent()->isLambda()
                               ? method->getParent()
                               : nullptr);
  arrivals.TraverseStmt(function.getBody());
  auto *constructor = llvm::dyn_cast<clang::CXXConstructorDecl>(&function);
  if (constructor != nullptr && !unit.fast)
    storedByInitializers(arrivals, *constructor);
  if (constructor != nullptr)
    for (const clang::CXXCtorInitializer *initializer : constructor->inits())
      if (initializer->getInit() != nullptr) {
        if (unit.fast && initializer->isAnyMemberInitializer() &&
            initializer->getInit()->isGLValue())
          arrivals.refers(initializer->getInit());
        else if (unit.fast && ast.getLangOpts().CPlusPlus &&
                 initializer->isAnyMemberInitializer())
          arrivals.keepsRead(*initializer->getInit());
        arrivals.TraverseStmt(initializer->getInit());
      }
  arrivals.finish();
}

namespace {

/// RFC 0037 amendment 17: marks the array field a string or formatting call
/// writes first (`strcpy(g.name, s)`), in code of any kind. The passes read
/// a field off LLVM's address of it, but a global's is a constant with no
/// type, and one moved in the field (`s->name + n`) names no field.
class WrittenFields final : public OwnCodeVisitor<WrittenFields> {
public:
  WrittenFields(TypeMarks &marks, const clang::Stmt *dividing)
      : marks(marks), dividing(dividing) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  /// RFC 0054 amendment 32: a function that is not safe gives out a part of a
  /// block.
  bool VisitReturnStmt(clang::ReturnStmt *exit) {
    if (dividing != nullptr && exit->getRetValue() != nullptr &&
        DividedMemory::divides(*exit->getRetValue(), *dividing))
      marks.divides(&*exit->child_begin());
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr || callee->getIdentifier() == nullptr ||
        (builtinOf(*callee) == 0 && !callee->isExternC()))
      return true;
    const auto match = libraryRowOf(*callee, call->getNumArgs());
    if (!match || match->entry == nullptr || match->entry->wide ||
        !match->entry->wrapperTakesLimit())
      return true;
    const std::optional<unsigned> row = match->entry->firstWritten();
    const int at = row ? match->callArgument(*row) : -1;
    if (at < 0 || static_cast<unsigned>(at) >= call->getNumArgs())
      return true;
    // (The callee is the call's first child.)
    mark(*std::next(call->child_begin(), at + 1));
    return true;
  }
  /// RFC 0058 amendment 20: the library's code stores a pointer into a
  /// member of its class as it does into an iterator, a value; where the
  /// class is a member of the program's, the pointer is a reference.
  bool VisitVarDecl(clang::VarDecl *variable) {
    const auto *record = variable->getType()->getAsCXXRecordDecl();
    if (record != nullptr && variable->hasLocalStorage() &&
        llvm::none_of(variable->specific_attrs<clang::AnnotateAttr>(),
                      [](const clang::AnnotateAttr *each) {
                        return each->getAnnotation() == HolderAnnotation;
                      }) &&
        holds(*record, 0))
      variable->addAttr(clang::AnnotateAttr::CreateImplicit(
          marks.ast, HolderAnnotation, nullptr, 0));
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

private:
  [[nodiscard]] bool library(const clang::CXXRecordDecl &record) const {
    return marks.ast.getSourceManager().isInSystemHeader(record.getLocation());
  }

  /// Whether `record`, a class of the program, has a member (of its own, of
  /// a base or of a member) of a library's class made for a pointer.
  [[nodiscard]] bool holds(const clang::CXXRecordDecl &record,
                           unsigned depth) const {
    if (depth > 8 || !record.hasDefinition() || library(record))
      return false;
    const auto held = [&](clang::QualType type) {
      type = marks.ast.getBaseElementType(type.getCanonicalType());
      const auto *each = type->getAsCXXRecordDecl();
      if (each == nullptr)
        return false;
      return library(*each) ? madeForPointer(*each, 0)
                            : holds(*each, depth + 1);
    };
    const clang::CXXRecordDecl &definition = *record.getDefinition();
    return llvm::any_of(definition.fields(),
                        [&](const clang::FieldDecl *field) {
                          return held(field->getType());
                        }) ||
           llvm::any_of(definition.bases(),
                        [&](const clang::CXXBaseSpecifier &base) {
                          return held(base.getType());
                        });
  }

  /// Whether an argument of the class template `record` was made from is a
  /// pointer to an object, or a class made for one.
  [[nodiscard]] static bool madeForPointer(const clang::CXXRecordDecl &record,
                                           unsigned depth) {
    const auto *made =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record);
    if (made == nullptr || depth > 8)
      return false;
    const std::function<bool(const clang::TemplateArgument &)> pointer =
        [&](const clang::TemplateArgument &argument) {
          if (argument.getKind() == clang::TemplateArgument::Pack)
            return llvm::any_of(argument.pack_elements(), pointer);
          if (argument.getKind() != clang::TemplateArgument::Type)
            return false;
          const clang::QualType type = argument.getAsType().getCanonicalType();
          if (type->isPointerType())
            return !type->isFunctionPointerType();
          const auto *inner = type->getAsCXXRecordDecl();
          return inner != nullptr && madeForPointer(*inner, depth + 1);
        };
    return llvm::any_of(made->getTemplateArgs().asArray(), pointer);
  }

  /// Follows a pointer's expression to the array it is computed from.
  void mark(clang::Stmt *&slot) {
    auto *expression = llvm::dyn_cast_or_null<clang::Expr>(slot);
    if (expression == nullptr || marks.seen(expression))
      return;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(expression);
        cast != nullptr &&
        cast->getCastKind() == clang::CK_ArrayToPointerDecay) {
      const auto *member =
          llvm::dyn_cast<clang::MemberExpr>(cast->getSubExpr()->IgnoreParens());
      const auto *field =
          member != nullptr
              ? llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl())
              : nullptr;
      const auto *array =
          marks.ast.getAsConstantArrayType(cast->getSubExpr()->getType());
      // A last array may run on (as RFC 0037 §10 has it).
      if (field != nullptr && array != nullptr && array->getSize() != 0 &&
          !field->getParent()->isUnion() &&
          field->getFieldIndex() + 1 != field->getParent()->getNumFields())
        marks.extent(&slot,
                     static_cast<std::uint64_t>(
                         marks.ast.getTypeSizeInChars(array).getQuantity()));
      return;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(expression);
        binary != nullptr && !binary->isAdditiveOp())
      return;
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expression)) {
      if (unary->getOpcode() != clang::UO_AddrOf)
        return;
      // `&a[i]`: the array the subscript is of.
      auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          unary->getSubExpr()->IgnoreParens());
      if (subscript != nullptr)
        for (clang::Stmt *&child : subscript->children())
          mark(child);
      return;
    }
    if (!llvm::isa<clang::ParenExpr, clang::CastExpr, clang::BinaryOperator>(
            expression) ||
        !expression->getType()->isPointerType())
      return;
    for (clang::Stmt *&child : expression->children())
      mark(child);
  }

  TypeMarks &marks;
  /// The body of a function that is not safe and returns a `void *`.
  const clang::Stmt *dividing;
};

} // namespace

void TypeMarks::divides(clang::Stmt **slot) {
  auto *original = llvm::cast<clang::Expr>(*slot);
  rewrites.push_back(
      {.original = original,
       .replacement = call(DividesMarker, original, 0, original->getExprLoc()),
       .slot = slot});
  rewrites.back().apply();
}

void TypeMarks::limitCalls(clang::FunctionDecl &function, bool safe) {
  if (!function.doesThisDeclarationHaveABody() ||
      function.isDependentContext() || function.getBody() == nullptr ||
      !limited.insert(&function).second)
    return;
  const bool divides = !safe && !ast.getLangOpts().CPlusPlus &&
                       function.getReturnType()->isVoidPointerType();
  WrittenFields(*this, divides ? function.getBody() : nullptr)
      .TraverseStmt(function.getBody());
}

void TypeMarks::findInside() {
  unit.storedPositions.clear();
  for (const clang::FieldDecl *field : unit.storedMembers)
    unit.storedPositions.push_back(isPositionMember(*field, unit, ast));
  for (const auto &[index, type] : unsaid) {
    SafeUnit::Arrival &arrival = unit.arrivals[index];
    if (arrival.member != 0 && unit.storedPositions[arrival.member - 1])
      arrival.unsaid = true;
    if (arrival.unsaid)
      arrival.inside = places.endsInside(type);
  }
}

void TypeMarks::collect() {
  layouts.collect(*ast.getTranslationUnitDecl());
}

//===-- E9: a tag from the tests the code makes (§4)
//-----------------------===//

/// `expression` without the macros and the parentheses it is written with
/// (`AS_OBJ(v)` and `IS_OBJ(v)` read one `v`).
static std::string printed(const clang::Expr &expression,
                           const clang::ASTContext &ast) {
  std::string text;
  llvm::raw_string_ostream out(text);
  expression.IgnoreParenImpCasts()->printPretty(
      out, nullptr, clang::PrintingPolicy(ast.getLangOpts()));
  return text;
}

static std::string sourceText(const clang::Expr &expression,
                              const clang::ASTContext &ast) {
  const clang::SourceManager &sources = ast.getSourceManager();
  const clang::SourceRange range = expression.getSourceRange();
  // (An argument of a macro, as `printf` is one where its calls are fortified,
  // is what is written there, not the whole call.)
  const clang::CharSourceRange written = clang::Lexer::makeFileCharRange(
      clang::CharSourceRange::getTokenRange(range), sources, ast.getLangOpts());
  return sourceText(written.isValid() ? written
                                      : sources.getExpansionRange(range),
                    sources, ast.getLangOpts())
      .str();
}

/// Where what is said of a member goes after: its declaration's end, or the
/// brace of a struct or a union with no name.
static clang::SourceLocation endOf(const clang::FieldDecl &member) {
  const clang::RecordDecl *record = completeRecord(member.getType());
  return member.isAnonymousStructOrUnion() && record != nullptr
             ? record->getBraceRange().getEnd()
             : member.getSourceRange().getEnd();
}

/// The value `constant` names, as the unions in `record` can write it: an
/// enumerator by its name, wherever a macro spells the test, or the number, if
/// the enumerator is declared after that, or in another file.
static std::string constantText(const clang::Expr &constant,
                                const clang::ASTContext &ast,
                                const clang::RecordDecl &record) {
  const clang::Expr *inner = constant.IgnoreParenImpCasts();
  clang::Expr::EvalResult number;
  bool seen = true;
  // (`struct value { enum { NUMBER, CALL } kind; union { … }; };`)
  clang::SourceLocation at = record.getBeginLoc();
  for (const clang::FieldDecl *field : record.fields())
    if (const clang::RecordDecl *within = completeRecord(field->getType());
        within != nullptr && within->isUnion()) {
      at = within->getBeginLoc();
      break;
    }
  forEachStatement(inner, [&](const clang::Stmt *each) {
    if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(each))
      seen = seen && ast.getSourceManager().isBeforeInTranslationUnit(
                         name->getDecl()->getLocation(), at);
  });
  if (!seen && inner->EvaluateAsInt(number, ast))
    return llvm::toString(number.Val.getInt(), 10);
  if (const auto *named = llvm::dyn_cast<clang::ConstantExpr>(inner))
    inner = named->getSubExpr()->IgnoreParenImpCasts();
  if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(inner))
    return reference->getDecl()->getNameAsString();
  if (!inner->getExprLoc().isMacroID())
    return sourceText(*inner, ast);
  return printed(*inner, ast);
}

namespace {

/// What one read of a union's member was tested under: the struct's field
/// and the values (their text and their value), or nothing.
struct Guard {
  const clang::FieldDecl *field = nullptr;
  std::vector<std::pair<std::string, std::uint64_t>> values;
  /// Whether it stands after a test that leaves, or on the other side of one:
  /// that may be a test of something else than what the union holds.
  bool derived = false;
  /// Whether the test is the field alone (`if (n->leaf)`), which may say
  /// something else, too.
  bool flag = false;
};

class Guards {
public:
  explicit Guards(clang::ASTContext &ast) : ast(ast) {}

  /// What `condition` says of an integer field `f` of `record` where it is
  /// `truth`, for a struct `base` spelled `text`: the values of
  /// `base->f == C` (or `C == base->f`), and of `base->f != C` where that is
  /// false. A value that the field does not have goes to `excluded`.
  std::optional<Guard> compared(const clang::Expr *condition,
                                const clang::RecordDecl &record,
                                const std::string &text, bool truth = true) {
    condition = condition->IgnoreParenImpCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(condition);
        unary != nullptr && unary->getOpcode() == clang::UO_LNot)
      return compared(unary->getSubExpr(), record, text, !truth);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(condition))
      return told(*call, record, text, truth);
    const auto *op = llvm::dyn_cast<clang::BinaryOperator>(condition);
    if (op == nullptr) {
      noteFlag(*condition, record, text, truth);
      return std::nullopt;
    }
    if (op->getOpcode() == (truth ? clang::BO_LAnd : clang::BO_LOr)) {
      auto left = compared(op->getLHS(), record, text, truth);
      auto right = compared(op->getRHS(), record, text, truth);
      return left ? left : right;
    }
    // One of two values: `e->kind == NAME || e->kind == TEXT`.
    if (op->isLogicalOp()) {
      const std::size_t before = excluded.size();
      const std::optional<Guard> noted = flag;
      auto left = compared(op->getLHS(), record, text, truth);
      const auto right = compared(op->getRHS(), record, text, truth);
      excluded.resize(before);
      flag = noted;
      if (!left || !right || left->field != right->field)
        return std::nullopt;
      left->values.insert(left->values.end(), right->values.begin(),
                          right->values.end());
      return left;
    }
    if (!op->isEqualityOp())
      return std::nullopt;
    for (const auto &[side, constant] :
         {std::pair{op->getLHS(), op->getRHS()},
          std::pair{op->getRHS(), op->getLHS()}}) {
      Guard guard;
      if (!fieldOf(side, record, text, guard))
        continue;
      clang::Expr::EvalResult result;
      if (constant->isValueDependent() || !constant->EvaluateAsInt(result, ast))
        continue;
      if (llvm::is_contained(stored, guard.field))
        return std::nullopt;
      const std::uint64_t value = result.Val.getInt().getZExtValue();
      if ((op->getOpcode() == clang::BO_EQ) != truth) {
        excluded.emplace_back(guard.field, value);
        return std::nullopt;
      }
      guard.values.emplace_back(constantText(*constant, ast, record), value);
      return guard;
    }
    return std::nullopt;
  }

  /// RFC 0061 amendment 100: the test that a function of the file is,
  /// `static bool is_cons(const value *v) { return v->type == CONS; }`, where
  /// it is asked of the struct spelled `text`.
  // NOLINTNEXTLINE(misc-no-recursion)
  std::optional<Guard> told(const clang::CallExpr &call,
                            const clang::RecordDecl &record,
                            const std::string &text, bool truth) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const auto *body = callee == nullptr
                           ? nullptr
                           : llvm::dyn_cast_or_null<clang::CompoundStmt>(
                                 callee->getBody(callee));
    const auto *only =
        body == nullptr || body->size() != 1
            ? nullptr
            : llvm::dyn_cast<clang::ReturnStmt>(body->body_front());
    if (only == nullptr || only->getRetValue() == nullptr || asked > 3)
      return std::nullopt;
    for (unsigned i = 0;
         i < std::min(call.getNumArgs(), callee->getNumParams()); ++i) {
      const clang::Expr *given = call.getArg(i)->IgnoreParenImpCasts();
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(given);
          address != nullptr && address->getOpcode() == clang::UO_AddrOf)
        given = address->getSubExpr();
      if (printed(*given, ast) != text)
        continue;
      ++asked;
      const auto before = std::exchange(stored, {});
      auto guard = compared(only->getRetValue(), record,
                            callee->getParamDecl(i)->getNameAsString(), truth);
      stored = before;
      --asked;
      if (guard && !llvm::is_contained(stored, guard->field))
        return guard;
    }
    return std::nullopt;
  }

  /// Whether `expression` reads an integer field of `record` from a struct
  /// spelled `text`.
  bool fieldOf(const clang::Expr *expression, const clang::RecordDecl &record,
               const std::string &text, Guard &guard) {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(expression->IgnoreParenImpCasts());
    if (member == nullptr)
      return false;
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr || field->getParent() != &record ||
        field->isBitField() ||
        !(field->getType()->isIntegerType() ||
          field->getType()->isEnumeralType()) ||
        printed(*member->getBase(), ast) != text)
      return false;
    guard.field = field;
    return true;
  }

  /// The guard of the read `member` of a union field of `record`, whose
  /// struct is spelled `text`.
  std::optional<Guard> of(const clang::MemberExpr &member,
                          const clang::RecordDecl &record,
                          const std::string &text) {
    excluded.clear();
    stored.clear();
    flag.reset();
    auto guard = around(member, record, text);
    return guard ? guard : flag;
  }

private:
  /// The statement that `child` is in: of what a local is initialized with, the
  /// declaration (`for (struct pair *p = v->u.first; p; p = p->next)`).
  [[nodiscard]] const clang::Stmt *above(const clang::Stmt &child) const {
    const auto parents = ast.getParents(child);
    if (parents.empty())
      return nullptr;
    const auto *declared = parents[0].get<clang::VarDecl>();
    if (declared == nullptr || !declared->isLocalVarDecl())
      return parents[0].get<clang::Stmt>();
    const auto around = ast.getParents(*declared);
    return around.empty() ? nullptr : around[0].get<clang::Stmt>();
  }

  std::optional<Guard> around(const clang::MemberExpr &member,
                              const clang::RecordDecl &record,
                              const std::string &text) {
    const clang::Stmt *child = &member;
    for (unsigned depth = 0; depth < 64; ++depth) {
      const clang::Stmt *parent = above(*child);
      if (parent == nullptr)
        return theOther();
      if (auto guard = under(*parent, *child, record, text))
        return guard;
      if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(parent))
        if (const auto *switched = switchOf(*block))
          return labels(*switched, *block, child, record, text);
      if (const auto *label = llvm::dyn_cast<clang::SwitchCase>(parent)) {
        // The first of a chain of labels (`case A: case B:`).
        const clang::SwitchCase *first = label;
        for (unsigned up = 0; up < 64; ++up) {
          const auto above = ast.getParents(*first);
          const auto *outer =
              above.empty() ? nullptr : above[0].get<clang::SwitchCase>();
          if (outer == nullptr || outer->getSubStmt() != first)
            break;
          first = outer;
        }
        if (const auto *switched = enclosingSwitch(*first))
          return chain(*switched, *first, record, text);
      }
      child = parent;
    }
    return std::nullopt;
  }

  /// RFC 0061 amendment 93: `condition`, a test of an integer field alone,
  /// which is `truth`: the innermost one of the read that is asked about. A
  /// field that is no `bool` counts if the file only gives it 0 and 1.
  void noteFlag(const clang::Expr &condition, const clang::RecordDecl &record,
                const std::string &text, bool truth) {
    Guard guard;
    if (flag || !fieldOf(&condition, record, text, guard) ||
        llvm::is_contained(stored, guard.field))
      return;
    const clang::QualType type = guard.field->getType();
    if (type->isEnumeralType() ||
        (!type->isBooleanType() && !onlySwitched(*guard.field)))
      return;
    const clang::LangOptions &options = ast.getLangOpts();
    const bool words =
        type->isBooleanType() && (options.Bool || options.C23 ||
                                  ast.Idents.get("true").hadMacroDefinition());
    llvm::StringRef value = truth ? "1" : "0";
    if (words)
      value = truth ? "true" : "false";
    guard.values.emplace_back(value.str(), truth ? 1 : 0);
    guard.flag = true;
    flag = std::move(guard);
  }

  /// Whether the file assigns `field`, and only 0, 1 and what a comparison
  /// gives.
  bool onlySwitched(const clang::FieldDecl &field) {
    const auto [at, fresh] = asFlags.try_emplace(&field, false);
    if (!fresh)
      return at->second;
    struct Assigned final : CodeVisitor<Assigned> {
      const clang::FieldDecl *field = nullptr;
      const clang::ASTContext *ast = nullptr;
      bool any = false;
      bool other = false;
      [[nodiscard]] bool names(const clang::Expr *place) const {
        const auto *member =
            llvm::dyn_cast<clang::MemberExpr>(place->IgnoreParenImpCasts());
        return member != nullptr && member->getMemberDecl() == field;
      }
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      bool VisitUnaryOperator(clang::UnaryOperator *op) {
        other = other || ((op->isIncrementDecrementOp() ||
                           op->getOpcode() == clang::UO_AddrOf) &&
                          names(op->getSubExpr()));
        return true;
      }
      bool VisitBinaryOperator(clang::BinaryOperator *op) {
        if (!op->isAssignmentOp() || !names(op->getLHS()))
          return true;
        any = true;
        const clang::Expr *value = op->getRHS()->IgnoreParenImpCasts();
        const auto *made = llvm::dyn_cast<clang::BinaryOperator>(value);
        const auto *turned = llvm::dyn_cast<clang::UnaryOperator>(value);
        clang::Expr::EvalResult result;
        const bool tells =
            (made != nullptr &&
             (made->isComparisonOp() || made->isLogicalOp())) ||
            (turned != nullptr && turned->getOpcode() == clang::UO_LNot) ||
            value->getType()->isBooleanType();
        const bool one = tells || (!value->isValueDependent() &&
                                   value->EvaluateAsInt(result, *ast) &&
                                   result.Val.getInt().getZExtValue() <= 1);
        other = other || op->getOpcode() != clang::BO_Assign || !one;
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    } assigned;
    assigned.field = &field;
    assigned.ast = &ast;
    assigned.TraverseDecl(ast.getTranslationUnitDecl());
    return asFlags[&field] = assigned.any && !assigned.other;
  }

  clang::ASTContext &ast;
  /// The flag that the read that is asked about is under, and what
  /// `onlySwitched` said of each field.
  std::optional<Guard> flag;
  llvm::DenseMap<const clang::FieldDecl *, bool> asFlags;
  /// Of the read that is asked about: the values that its tests exclude, and
  /// the fields that are assigned between a test and the read.
  llvm::SmallVector<std::pair<const clang::FieldDecl *, std::uint64_t>, 4>
      excluded;
  llvm::SmallVector<const clang::FieldDecl *, 2> stored;
  /// How many functions that only test the one that is read is within.
  unsigned asked = 0;

  /// What `parent` tests before `child`, a part of it, runs.
  std::optional<Guard> under(const clang::Stmt &parent,
                             const clang::Stmt &child,
                             const clang::RecordDecl &record,
                             const std::string &text) {
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&parent)) {
      if (branch->getThen() == &child)
        return compared(branch->getCond(), record, text);
      if (branch->getElse() == &child)
        return derived(compared(branch->getCond(), record, text, false));
    } else if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(&parent)) {
      if (loop->getBody() == &child)
        return compared(loop->getCond(), record, text);
    } else if (const auto *steps = llvm::dyn_cast<clang::ForStmt>(&parent)) {
      // (`for (; v->type == CONS; v = v->u.cons.cdr)`.)
      if (steps->getCond() != nullptr &&
          (steps->getBody() == &child || steps->getInc() == &child))
        return compared(steps->getCond(), record, text);
    } else if (const auto *choice =
                   llvm::dyn_cast<clang::ConditionalOperator>(&parent)) {
      if (choice->getTrueExpr() == &child)
        return compared(choice->getCond(), record, text);
      if (choice->getFalseExpr() == &child)
        return derived(compared(choice->getCond(), record, text, false));
    } else if (const auto *both =
                   llvm::dyn_cast<clang::BinaryOperator>(&parent)) {
      if (both->getOpcode() == clang::BO_LAnd && both->getRHS() == &child)
        return compared(both->getLHS(), record, text);
      if (both->getOpcode() == clang::BO_LOr && both->getRHS() == &child)
        return derived(compared(both->getLHS(), record, text, false));
    } else if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(&parent);
               block != nullptr && switchOf(*block) == nullptr) {
      return derived(afterTests(*block, child, record, text));
    }
    return std::nullopt;
  }

  static std::optional<Guard> derived(std::optional<Guard> guard) {
    if (guard)
      guard->derived = true;
    return guard;
  }

  /// The tests before `child` in `block` that leave where they fail
  /// (`if (e->kind != TEXT) return 0;`).
  std::optional<Guard> afterTests(const clang::CompoundStmt &block,
                                  const clang::Stmt &child,
                                  const clang::RecordDecl &record,
                                  const std::string &text) {
    llvm::SmallVector<const clang::Stmt *, 8> before;
    for (const clang::Stmt *each : block.body()) {
      if (each == &child)
        break;
      before.push_back(each);
    }
    for (const clang::Stmt *each : llvm::reverse(before)) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each)) {
        Guard to;
        if (assign->isAssignmentOp() &&
            fieldOf(assign->getLHS(), record, text, to))
          stored.push_back(to.field);
        continue;
      }
      const auto *branch = llvm::dyn_cast<clang::IfStmt>(each);
      if (branch != nullptr && branch->getElse() == nullptr &&
          leaves(*branch->getThen()))
        if (auto guard = compared(branch->getCond(), record, text, false))
          return guard;
    }
    return std::nullopt;
  }

  /// Whether nothing after `statement` runs once it did.
  static bool leaves(const clang::Stmt &statement) {
    const clang::Stmt *last = &statement;
    while (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(last)) {
      if (block->body_empty())
        return false;
      last = block->body_back();
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(last)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      return callee != nullptr && callee->isNoReturn();
    }
    return llvm::isa<clang::ReturnStmt, clang::BreakStmt, clang::ContinueStmt,
                     clang::GotoStmt>(last);
  }

  /// The one value that an enumeration has beside those that the tests
  /// exclude (`if (e->kind == TEXT) …; else …`).
  std::optional<Guard> theOther() {
    if (excluded.empty())
      return std::nullopt;
    Guard guard;
    guard.field = excluded.front().first;
    const auto *declared = guard.field->getType()->getAsEnumDecl();
    const auto *kinds =
        declared == nullptr ? nullptr : declared->getDefinition();
    if (kinds == nullptr)
      return std::nullopt;
    for (const clang::EnumConstantDecl *each : kinds->enumerators()) {
      const std::uint64_t value = each->getInitVal().getZExtValue();
      if (!llvm::is_contained(excluded, std::pair{guard.field, value}))
        guard.values.emplace_back(each->getNameAsString(), value);
    }
    if (guard.values.size() != 1)
      return std::nullopt;
    return derived(guard);
  }

  const clang::SwitchStmt *switchOf(const clang::CompoundStmt &block) {
    const auto parents = ast.getParents(block);
    if (parents.empty())
      return nullptr;
    const auto *switched = parents[0].get<clang::SwitchStmt>();
    return switched != nullptr && switched->getBody() == &block ? switched
                                                                : nullptr;
  }

  const clang::SwitchStmt *enclosingSwitch(const clang::Stmt &statement) {
    const clang::Stmt *at = &statement;
    for (unsigned depth = 0; depth < 64; ++depth) {
      const auto parents = ast.getParents(*at);
      if (parents.empty())
        return nullptr;
      at = parents[0].get<clang::Stmt>();
      if (at == nullptr)
        return nullptr;
      if (const auto *switched = llvm::dyn_cast<clang::SwitchStmt>(at))
        return switched;
    }
    return nullptr;
  }

  /// The values of a chain of labels (`case A: case B:`), ending at the
  /// statement; none with a `default`.
  std::optional<Guard> chain(const clang::SwitchStmt &switched,
                             const clang::SwitchCase &first,
                             const clang::RecordDecl &record,
                             const std::string &text) {
    Guard guard;
    if (!fieldOf(switched.getCond(), record, text, guard))
      return std::nullopt;
    for (const clang::Stmt *at = &first;;) {
      const auto *label = llvm::dyn_cast<clang::CaseStmt>(at);
      if (llvm::isa<clang::DefaultStmt>(at))
        return std::nullopt;
      if (label == nullptr)
        break;
      clang::Expr::EvalResult result;
      if (label->getRHS() != nullptr ||
          !label->getLHS()->EvaluateAsInt(result, ast))
        return std::nullopt;
      guard.values.emplace_back(constantText(*label->getLHS(), ast, record),
                                result.Val.getInt().getZExtValue());
      at = label->getSubStmt();
    }
    return guard;
  }

  /// A statement of a switch's body: the labels before it, back to the
  /// last `break` or `return`.
  std::optional<Guard> labels(const clang::SwitchStmt &switched,
                              const clang::CompoundStmt &block,
                              const clang::Stmt *child,
                              const clang::RecordDecl &record,
                              const std::string &text) {
    const clang::SwitchCase *label = nullptr;
    for (const clang::Stmt *each : block.body()) {
      if (each == child)
        break;
      if (const auto *found = llvm::dyn_cast<clang::SwitchCase>(each))
        label = found;
      else if (llvm::isa<clang::BreakStmt, clang::ReturnStmt>(each))
        label = nullptr;
    }
    if (label == nullptr)
      return std::nullopt;
    return chain(switched, *label, record, text);
  }
};

/// What E9 found of one union field: the field, each member's values.
struct Evidence {
  bool known = false;
  bool consistent = true;
  const clang::FieldDecl *tag = nullptr;
  llvm::DenseMap<const clang::FieldDecl *,
                 std::vector<std::pair<std::string, std::uint64_t>>>
      values;
};

} // namespace

static Evidence gather(const clang::FieldDecl &unionField,
                       clang::ASTContext &ast) {
  struct Reads final : CodeVisitor<Reads> {
    const clang::FieldDecl *unionField = nullptr;
    clang::ASTContext *ast = nullptr;
    Guards *guards = nullptr;
    Evidence evidence;
    llvm::DenseSet<const clang::Expr *> written;
    std::vector<const clang::InitListExpr *> made;
    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
    [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
      return true;
    }
    bool VisitInitListExpr(clang::InitListExpr *list) {
      if (!list->isSemanticForm() && list->getSemanticForm() != nullptr)
        list = list->getSemanticForm();
      if (list->getType()->getAsRecordDecl() == unionField->getParent() &&
          !llvm::is_contained(made, list))
        made.push_back(list);
      return true;
    }
    /// RFC 0061 amendment 51: the uses of members under no test, with their
    /// structs. One that follows an assignment of the tag is for that value
    /// (`n->kind = ITEM; n->as.list.start = 1;`), and so is one after the call
    /// that made the struct with it (amendment 63).
    std::vector<std::pair<const clang::MemberExpr *, std::string>> untested;
    void addStored() {
      if (evidence.tag == nullptr)
        return;
      for (const auto &[member, text] : untested) {
        const auto *chosen =
            llvm::cast<clang::FieldDecl>(member->getMemberDecl());
        // (Amendment 107: a store under a test, `case NUMBER: v->as.number =
        // n;`.)
        if (const auto guard =
                written.contains(member)
                    ? guards->of(*member, *unionField->getParent(), text)
                    : std::nullopt;
            guard && !guard->flag && guard->field == evidence.tag) {
          if (!saysAnother(*chosen, *guard))
            add(*chosen, *guard);
          continue;
        }
        if (const clang::Expr *constant = storedBefore(*member, text)) {
          clang::Expr::EvalResult result;
          if (constant->isValueDependent() ||
              !constant->EvaluateAsInt(result, *ast))
            continue;
          const std::uint64_t value = result.Val.getInt().getZExtValue();
          if (llvm::none_of(evidence.values, [&](const auto &each) {
                return llvm::is_contained(llvm::make_second_range(each.second),
                                          value);
              }))
            evidence.values[chosen].emplace_back(
                constantText(*constant, *ast, *unionField->getParent()), value);
        }
      }
    }
    /// What the last statement before `member`'s that assigns the tag of the
    /// struct spelled `text` gives it; null if that is not known.
    const clang::Expr *storedBefore(const clang::MemberExpr &member,
                                    const std::string &text) {
      const auto stores = [&](const clang::Stmt *statement) {
        const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
            llvm::dyn_cast_or_null<clang::Expr>(statement));
        const auto *to =
            assign == nullptr || assign->getOpcode() != clang::BO_Assign
                ? nullptr
                : llvm::dyn_cast<clang::MemberExpr>(
                      assign->getLHS()->IgnoreParens());
        return to != nullptr && to->getMemberDecl() == evidence.tag &&
                       printed(*to->getBase(), *ast) == text
                   ? assign
                   : nullptr;
      };
      // (`Expr *e = node(p, NUMBER);`: the call that made the struct was given
      // one value of the tag's type.)
      const auto makes = [&](const clang::Stmt *statement)
          -> std::optional<const clang::Expr *> {
        const clang::Expr *value = nullptr;
        const auto *declared =
            llvm::dyn_cast_or_null<clang::DeclStmt>(statement);
        const auto *local =
            declared == nullptr || !declared->isSingleDecl()
                ? nullptr
                : llvm::dyn_cast<clang::VarDecl>(declared->getSingleDecl());
        const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
            llvm::dyn_cast_or_null<clang::Expr>(statement));
        if (local != nullptr && local->getName() == text)
          value = local->getInit();
        else if (assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
                 printed(*assign->getLHS(), *ast) == text)
          value = assign->getRHS();
        else
          return std::nullopt;
        // (`value v = {.kind = NUMBER}; v.as.number = d;`.)
        const clang::Expr *literally =
            value == nullptr ? nullptr : value->IgnoreParenCasts();
        if (const auto *literal =
                llvm::dyn_cast_or_null<clang::CompoundLiteralExpr>(literally))
          literally = literal->getInitializer();
        if (const auto *list =
                llvm::dyn_cast_or_null<clang::InitListExpr>(literally)) {
          if (!list->isSemanticForm() && list->getSemanticForm() != nullptr)
            list = list->getSemanticForm();
          const unsigned at = evidence.tag->getFieldIndex();
          const clang::Expr *given =
              list->getType()->getAsRecordDecl() != unionField->getParent() ||
                      at >= list->getNumInits()
                  ? nullptr
                  : list->getInit(at);
          return llvm::isa_and_nonnull<clang::ImplicitValueInitExpr>(given)
                     ? nullptr
                     : given;
        }
        const auto *call =
            value == nullptr
                ? nullptr
                : llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenCasts());
        const clang::FunctionDecl *callee =
            call == nullptr ? nullptr : call->getDirectCallee();
        const clang::EnumDecl *kinds = evidence.tag->getType()->getAsEnumDecl();
        const clang::Expr *constant = nullptr;
        for (unsigned i = 0;
             callee != nullptr && kinds != nullptr &&
             i < std::min(call->getNumArgs(), callee->getNumParams());
             ++i)
          if (callee->getParamDecl(i)->getType()->getAsEnumDecl() == kinds) {
            if (constant != nullptr)
              return nullptr;
            constant = call->getArg(i);
          }
        return constant;
      };
      const clang::Stmt *child = &member;
      for (unsigned depth = 0; depth < 64; ++depth) {
        const auto parents = ast->getParents(*child);
        const auto *parent =
            parents.empty() ? nullptr : parents[0].get<clang::Stmt>();
        if (parent == nullptr)
          return nullptr;
        if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(parent)) {
          const clang::Expr *last = nullptr;
          for (const clang::Stmt *each : block->body()) {
            if (each == child)
              break;
            if (const clang::BinaryOperator *assign = stores(each))
              last = assign->getRHS();
            else if (const auto given = makes(each))
              last = *given;
            else if (last != nullptr && llvm::isa<clang::SwitchCase>(each))
              last = nullptr;
          }
          if (last != nullptr)
            return last;
        }
        child = parent;
      }
      return nullptr;
    }
    /// RFC 0061 amendment 40: a literal says the tag and the member at once
    /// (`(Value){VAL_BOOL, {.boolean = b}}`). One that stores zero, for a
    /// value that no member holds, is asked only where nothing else says.
    void addMade() {
      if (evidence.tag == nullptr)
        return;
      for (const bool zeros : {false, true})
        for (const clang::InitListExpr *list : made)
          addMade(*list, zeros);
    }
    void addMade(const clang::InitListExpr &list, bool zeros) {
      const unsigned tagged = evidence.tag->getFieldIndex();
      const unsigned held = unionField->getFieldIndex();
      if (list.getNumInits() <= std::max(tagged, held))
        return;
      const clang::Expr *constant = list.getInit(tagged);
      const auto *member =
          llvm::dyn_cast<clang::InitListExpr>(list.getInit(held));
      clang::Expr::EvalResult result;
      if (constant == nullptr || member == nullptr ||
          llvm::isa<clang::ImplicitValueInitExpr>(constant) ||
          constant->isValueDependent() ||
          !constant->EvaluateAsInt(result, *ast))
        return;
      const clang::FieldDecl *chosen = member->getInitializedFieldInUnion();
      if (chosen == nullptr || member->getNumInits() != 1)
        return;
      const clang::Expr *stored = member->getInit(0)->IgnoreParenImpCasts();
      const auto *integer = llvm::dyn_cast<clang::IntegerLiteral>(stored);
      const auto *real = llvm::dyn_cast<clang::FloatingLiteral>(stored);
      const bool zero = llvm::isa<clang::ImplicitValueInitExpr>(stored) ||
                        (integer != nullptr && integer->getValue().isZero()) ||
                        (real != nullptr && real->getValue().isZero());
      if (zero != zeros || (zero && !evidence.values[chosen].empty()))
        return;
      const std::uint64_t value = result.Val.getInt().getZExtValue();
      for (const auto &each : evidence.values)
        if (llvm::is_contained(llvm::make_second_range(each.second), value))
          return;
      evidence.values[chosen].emplace_back(
          constantText(*constant, *ast, *unionField->getParent()), value);
    }
    bool VisitBinaryOperator(clang::BinaryOperator *op) {
      if (op->isAssignmentOp())
        written.insert(op->getLHS()->IgnoreParens());
      return true;
    }
    bool VisitMemberExpr(clang::MemberExpr *member) {
      const auto *base = llvm::dyn_cast<clang::MemberExpr>(
          member->getBase()->IgnoreParenImpCasts());
      const auto *chosen =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (base == nullptr || base->getMemberDecl() != unionField ||
          chosen == nullptr ||
          ast->getSourceManager().isInSystemHeader(member->getExprLoc()))
        return true;
      if (written.contains(member)) {
        untested.emplace_back(member, printed(*base->getBase(), *ast));
        return true;
      }
      const auto guard = guards->of(*member, *unionField->getParent(),
                                    printed(*base->getBase(), *ast));
      // A read under no test is checked when it runs, under the tag the
      // others say; a read under another field's test leaves the choice to
      // the program.
      if (!guard) {
        untested.emplace_back(member, printed(*base->getBase(), *ast));
        return true;
      }
      if (guard->flag)
        flags.emplace_back(chosen, *guard);
      else if (guard->derived)
        derived.emplace_back(chosen, *guard);
      else if (evidence.tag != nullptr && evidence.tag != guard->field)
        evidence.consistent = false;
      else
        add(*chosen, *guard);
      return true;
    }
    void add(const clang::FieldDecl &chosen, const Guard &guard) {
      evidence.known = true;
      evidence.tag = guard.field;
      auto &values = evidence.values[&chosen];
      for (const auto &value : guard.values)
        if (llvm::none_of(values, [&](const auto &each) {
              return each.second == value.second;
            }))
          values.push_back(value);
    }
    /// RFC 0061 amendment 60: the reads after a test that leaves, or on the
    /// other side of one. They say nothing against what the others say.
    std::vector<std::pair<const clang::FieldDecl *, Guard>> derived;
    void addDerived() {
      if (evidence.tag == nullptr && !derived.empty()) {
        const clang::FieldDecl *first = derived.front().second.field;
        if (llvm::any_of(derived, [&](const auto &each) {
              return each.second.field != first;
            }))
          return;
        evidence.tag = first;
      }
      for (const auto &[chosen, guard] : derived)
        if (evidence.tag == guard.field && !saysAnother(*chosen, guard))
          add(*chosen, guard);
    }
    /// Amendment 93: the reads under a test of a field alone. They say what
    /// the union holds if nothing else does, all of them test one field, and
    /// each of its two values goes with a member of its own.
    std::vector<std::pair<const clang::FieldDecl *, Guard>> flags;
    void addFlags() {
      if (flags.empty() || !evidence.consistent)
        return;
      const clang::FieldDecl *first = flags.front().second.field;
      std::array<const clang::FieldDecl *, 2> members{};
      for (const auto &[chosen, guard] : flags) {
        const clang::FieldDecl *&of = members.at(guard.values.front().second);
        if (guard.field != first || (of != nullptr && of != chosen))
          return;
        of = chosen;
      }
      // (`if (v->dirty) save(v->u.text);` alone may say something else.)
      if (evidence.tag == nullptr
              ? members[0] == nullptr || members[1] == nullptr
              : evidence.tag != first)
        return;
      for (const auto &[chosen, guard] : flags)
        if (!saysAnother(*chosen, guard))
          add(*chosen, guard);
    }
    /// Whether the reads of another member name a value of `guard`.
    [[nodiscard]] bool saysAnother(const clang::FieldDecl &chosen,
                                   const Guard &guard) const {
      return llvm::any_of(evidence.values, [&](const auto &each) {
        return each.first != &chosen &&
               llvm::any_of(each.second, [&](const auto &value) {
                 return llvm::is_contained(
                     llvm::make_second_range(guard.values), value.second);
               });
      });
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  } reads;
  Guards guards(ast);
  reads.unionField = &unionField;
  reads.ast = &ast;
  reads.guards = &guards;
  reads.TraverseDecl(ast.getTranslationUnitDecl());
  reads.addDerived();
  reads.addFlags();
  reads.addStored();
  reads.addMade();
  return reads.evidence;
}

std::optional<Want> tagWant(const clang::MemberExpr &member,
                            clang::ASTContext &ast, std::string *tag) {
  const auto *base = llvm::dyn_cast<clang::MemberExpr>(
      member.getBase()->IgnoreParenImpCasts());
  const auto *unionField =
      base != nullptr ? llvm::dyn_cast<clang::FieldDecl>(base->getMemberDecl())
                      : nullptr;
  if (unionField == nullptr || unionField->getParent()->isUnion() ||
      completeRecord(unionField->getType()) == nullptr ||
      taggedUnion(*unionField))
    return std::nullopt;
  static llvm::DenseMap<const clang::FieldDecl *, Evidence> cache;
  auto found = cache.find(unionField);
  if (found == cache.end())
    found = cache.try_emplace(unionField, gather(*unionField, ast)).first;
  const Evidence &evidence = found->second;
  if (!evidence.known || !evidence.consistent || evidence.tag == nullptr)
    return std::nullopt;
  if (tag != nullptr)
    *tag = evidence.tag->getNameAsString();
  const clang::SourceManager &sources = ast.getSourceManager();
  const auto after = [&](clang::SourceLocation at) {
    return clang::Lexer::getLocForEndOfToken(sources.getFileLoc(at), 0, sources,
                                             ast.getLangOpts());
  };
  Want wanted;
  wanted.kind = Want::Kind::Write;
  wanted.declaration = unionField;
  wanted.level = "likely";
  wanted.aspect = "tag";
  wanted.fact = "tagged_by(" + evidence.tag->getNameAsString() + ")";
  wanted.macros = true;
  // The union's members, each with the values its reads were under; one
  // that holds a pointer and is read under none leaves the choice to the
  // program.
  const clang::RecordDecl *self = completeRecord(unionField->getType());
  for (const clang::FieldDecl *each : self->fields()) {
    const auto values = evidence.values.find(each);
    if (values == evidence.values.end() || values->second.empty()) {
      if (notPlain(each->getType()))
        return std::nullopt;
      continue;
    }
    std::string list;
    for (const auto &[text, value] : values->second)
      list += (list.empty() ? "" : ", ") + text;
    wanted.insertions.emplace_back(after(endOf(*each)),
                                   " WEAVEC_WHEN(" + list + ")");
  }
  const clang::SourceLocation unionEnd = after(endOf(*unionField));
  wanted.insertions.emplace_back(
      unionEnd, " WEAVEC_TAGGED_BY(" + evidence.tag->getNameAsString() + ")");
  wanted.description =
      "declare 'WEAVEC_TAGGED_BY(" + evidence.tag->getNameAsString() +
      ")' on '" + unionField->getNameAsString() +
      "' and 'WEAVEC_WHEN' on its members, by the tests of '" +
      evidence.tag->getNameAsString() + "' its reads are under";
  return wanted;
}

/// RFC 0061 amendment 26: `chosen`, a member of the tagged union `unionField`
/// that says no value of the tag: those that its reads in this file are under.
/// (Another file, which reads other members, said that the union is tagged.)
static std::optional<Want> whenWant(const clang::FieldDecl &chosen,
                                    const clang::FieldDecl &unionField,
                                    clang::ASTContext &ast) {
  const Evidence evidence = gather(unionField, ast);
  const auto values = evidence.values.find(&chosen);
  const auto tagged = taggedUnion(unionField);
  if (!evidence.known || !evidence.consistent || evidence.tag == nullptr ||
      !tagged || evidence.tag->getName() != tagged->tagName ||
      values == evidence.values.end() || values->second.empty())
    return std::nullopt;
  std::string list;
  for (const auto &[text, value] : values->second)
    list += (list.empty() ? "" : ", ") + text;
  const clang::SourceManager &sources = ast.getSourceManager();
  Want wanted;
  wanted.kind = Want::Kind::Write;
  wanted.declaration = &chosen;
  wanted.level = "likely";
  wanted.aspect = "tag";
  wanted.fact = "when(" + list + ")";
  wanted.macros = true;
  wanted.insertions.emplace_back(
      clang::Lexer::getLocForEndOfToken(sources.getFileLoc(endOf(chosen)), 0,
                                        sources, ast.getLangOpts()),
      " WEAVEC_WHEN(" + list + ")");
  wanted.description = "declare 'WEAVEC_WHEN(" + list + ")' on '" +
                       memberName(chosen) + "', by the tests of '" +
                       tagged->tagName + "' its reads are under";
  return wanted;
}

//===-- The rules (§3.2) ---------------------------------------------===//

/// A tagged union in a message: by its name, if it has one.
static std::string named(const clang::FieldDecl &field) {
  return field.isAnonymousStructOrUnion() ? "the union"
                                          : "'" + field.getNameAsString() + "'";
}

namespace {

class UnionRules final : public CodeVisitor<UnionRules> {
public:
  UnionRules(clang::ASTContext &ast, const TypeRuleReport &report,
             FixPlanner *fixes)
      : ast(ast), report(report), fixes(fixes) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  bool VisitStmt(clang::Stmt *statement) {
    unused.visit(*statement);
    return true;
  }

  bool TraverseMemberExpr(clang::MemberExpr *member) {
    // The base of a member access is a use of the union through its
    // struct; anything else that names the union is a use of it apart.
    if (const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl())) {
      const auto tagged = taggedUnion(*field);
      if (tagged && tagged->problem.empty() && !bases.contains(member)) {
        report(member->getMemberLoc(), "union-pointer",
               named(*field) + " is used without '" + tagged->tagName + "'",
               "use a member of it, or copy the struct that holds both");
      }
    }
    if (const auto *base = llvm::dyn_cast<clang::MemberExpr>(
            member->getBase()->IgnoreParenImpCasts()))
      bases.insert(base);
    return RecursiveASTVisitor::TraverseMemberExpr(member);
  }

  /// Amendment 50: a local may name a member.
  bool VisitVarDecl(clang::VarDecl *variable) {
    const clang::MemberExpr *member = memberNamed(*variable);
    if (member == nullptr)
      return true;
    if (!names) {
      MemberNames all(ast);
      all.TraverseStmt(
          llvm::cast<clang::FunctionDecl>(variable->getParentFunctionOrMethod())
              ->getBody());
      names = all.results();
    }
    if (names->contains(variable))
      lent.insert(member);
    return true;
  }

  /// Amendment 35: a call may be lent a part of a member.
  /// (What a fortified call asks of its argument reads nothing.)
  bool VisitCallExpr(clang::CallExpr *call) {
    if (asksObjectSize(*call) && call->getNumArgs() > 0)
      lent.insert(partOfUnion(*call->getArg(0)));
    for (unsigned i = 0; i < call->getNumArgs(); ++i)
      if (const clang::MemberExpr *member =
              lentMember(*call, i, unused.contains(*call), ast))
        lent.insert(member);
    return true;
  }

  bool VisitMemberExpr(clang::MemberExpr *member) {
    // A tag is changed by an assignment, which clears its union; nothing
    // else may hold its address.
    if (const auto *tag =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        tag != nullptr && tagOf(*tag) != nullptr &&
        escapes(*member, /*tag=*/true))
      report(member->getMemberLoc(), "union-pointer",
             "'" + tag->getNameAsString() + "' is the tag of " +
                 named(*tagOf(*tag)) +
                 ": it is changed only by an assignment, which clears the "
                 "union",
             "assign it ('x->" + tag->getNameAsString() +
                 " = value'), and read it by value");
    const clang::MemberExpr *field = unionAccess(*member);
    if (field == nullptr)
      return true;
    if (!lent.contains(member) && escapes(*member, /*tag=*/false)) {
      const auto *chosen =
          llvm::cast<clang::FieldDecl>(member->getMemberDecl());
      const auto *unionField =
          llvm::cast<clang::FieldDecl>(field->getMemberDecl());
      report(member->getMemberLoc(), "union-pointer",
             "the address of '" + memberName(*chosen) +
                 "' would outlive the check of '" +
                 taggedUnion(*unionField)->tagName + "'",
             (ast.getLangOpts().CPlusPlus
                  ? "copy '"
                  : "give it to the call that uses it, which may not keep "
                    "it, or to a local pointer that is only used in place "
                    "('p->x'), copy '") +
                 memberName(*chosen) + "' out, or pass '" +
                 unionField->getParent()->getNameAsString() + "'");
    }
    const auto tagged =
        taggedUnion(*llvm::cast<clang::FieldDecl>(field->getMemberDecl()));
    const auto *chosen =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (chosen != nullptr && !tagged->when.contains(chosen)) {
      if (fixes != nullptr)
        if (std::optional<Want> wanted = whenWant(
                *chosen, *llvm::cast<clang::FieldDecl>(field->getMemberDecl()),
                ast))
          fixes->want(member->getMemberLoc(), *std::move(wanted));
      report(member->getMemberLoc(), "union-pointer",
             "'" + memberName(*chosen) +
                 "' has no 'WEAVEC_WHEN': no "
                 "value of '" +
                 tagged->tagName + "' is for it",
             "say the values of '" + tagged->tagName +
                 "' it is for: 'WEAVEC_WHEN(…)' after its name");
    }
    return true;
  }

  /// A member pointer to a tag or to a tagged union's member.
  bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
    const auto *field = llvm::dyn_cast<clang::FieldDecl>(reference->getDecl());
    if (field == nullptr)
      return true;
    const bool member =
        field->getParent()->isUnion() &&
        llvm::any_of(field->getParent()->getParent()->decls(),
                     [&](const clang::Decl *each) {
                       const auto *other =
                           llvm::dyn_cast<clang::FieldDecl>(each);
                       return other != nullptr &&
                              other->getType()->getAsRecordDecl() ==
                                  field->getParent() &&
                              taggedUnion(*other).has_value();
                     });
    if (tagOf(*field) != nullptr || member || taggedUnion(*field))
      report(reference->getLocation(), "union-pointer",
             "a member pointer to '" + field->getNameAsString() +
                 "' would reach a tagged union apart from its check",
             "use the member through its struct");
    return true;
  }

  bool VisitInitListExpr(clang::InitListExpr *list) {
    agrees(list->isSemanticForm() ? *list : *list->getSemanticForm());
    return true;
  }

  bool VisitCompoundStmt(clang::CompoundStmt *block) {
    memberBeforeTag(*block);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

private:
  /// The calls whose results nothing uses.
  UnusedCalls unused;
  clang::ASTContext &ast;
  const TypeRuleReport &report;
  FixPlanner *fixes;
  llvm::DenseSet<const clang::MemberExpr *> bases;
  llvm::DenseSet<const clang::MemberExpr *> lent;
  llvm::DenseSet<const clang::InitListExpr *> lists;
  /// Amendment 50: the locals of the function that name members.
  std::optional<llvm::DenseSet<const clang::VarDecl *>> names;

  /// Whether the glvalue `at` (a tagged union's member, or a tag) is used
  /// other than as the rules allow: read, assigned or stepped, a member or
  /// an element of it used so, copied as a whole, or (a member without
  /// pointers, not a tag) taken as a pointer to `const`.
  bool escapes(const clang::Expr &at, bool tag) {
    const clang::Stmt *child = &at;
    const bool plain = !notPlain(at.getType());
    for (unsigned depth = 0; depth < 32; ++depth) {
      const auto parents = ast.getParents(*child);
      if (parents.empty())
        return false;
      if (const auto *variable = parents[0].get<clang::VarDecl>())
        return variable->getType()->isReferenceType();
      const auto *parent = parents[0].get<clang::Stmt>();
      if (parent == nullptr)
        return false;
      // (The end of what a statement makes: `t.u.pair = Pair{p, 1};`.)
      if (llvm::isa<clang::ParenExpr, clang::ExprWithCleanups>(parent)) {
        child = parent;
        continue;
      }
      if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(parent)) {
        switch (cast->getCastKind()) {
        case clang::CK_LValueToRValue:
          return false;
        case clang::CK_NoOp:
          child = parent;
          continue;
        case clang::CK_ArrayToPointerDecay: {
          // An element read or written in place.
          const auto above = ast.getParents(*parent);
          const auto *subscript =
              above.empty() ? nullptr
                            : above[0].get<clang::ArraySubscriptExpr>();
          if (subscript != nullptr && subscript->getBase() == parent && !tag) {
            child = subscript;
            continue;
          }
          return true;
        }
        default:
          return cast->isGLValue();
        }
      }
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(parent)) {
        if (member->getBase() == child && !member->isArrow() && !tag &&
            !llvm::isa<clang::CXXMethodDecl>(member->getMemberDecl())) {
          child = parent;
          continue;
        }
        return true;
      }
      if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(parent)) {
        // In C++ an assignment, and a comma, give their left or right side
        // as a glvalue: what is done with that is what is done with it.
        if (op->isGLValue() &&
            ((op->isAssignmentOp() && op->getLHS() == child) ||
             (op->getOpcode() == clang::BO_Comma && op->getRHS() == child))) {
          child = parent;
          continue;
        }
        return false;
      }
      if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(parent)) {
        if (op->isIncrementDecrementOp())
          return false;
        if (op->getOpcode() == clang::UO_AddrOf)
          return tag || !plain ||
                 !op->getType()->getPointeeType().isConstQualified();
        return false;
      }
      if (llvm::isa<clang::ConditionalOperator,
                    clang::BinaryConditionalOperator>(parent))
        return llvm::cast<clang::Expr>(parent)->isGLValue();
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(parent)) {
        // An argument bound to a reference, or the object of a member call.
        if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
            member != nullptr && member->getImplicitObjectArgument() == child)
          return true;
        const clang::FunctionDecl *callee = call->getDirectCallee();
        // An assignment of a struct whose copy is its bytes, as in C.
        if (const auto *copies =
                llvm::dyn_cast_or_null<clang::CXXMethodDecl>(callee);
            copies != nullptr && copies->isTrivial() &&
            (copies->isCopyAssignmentOperator() ||
             copies->isMoveAssignmentOperator()) &&
            llvm::isa<clang::CXXOperatorCallExpr>(call)) {
          if (call->getArg(0) != child)
            return false;
          child = parent;
          continue;
        }
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (call->getArg(i) == child) {
            const unsigned skip = objectArguments(*call);
            if (callee == nullptr || i < skip ||
                i - skip >= callee->getNumParams())
              return true;
            return callee->getParamDecl(i - skip)->getType()->isReferenceType();
          }
        return true;
      }
      if (const auto *construct =
              llvm::dyn_cast<clang::CXXConstructExpr>(parent))
        return !(construct->getConstructor()->isCopyOrMoveConstructor() &&
                 construct->getConstructor()->isTrivial());
      // (A function returning a reference to it: Safe C++'s `escape`
      // rejects a borrow of a parameter returned without a mark; with one,
      // the caller's use is checked as its own.)
      if (llvm::isa<clang::ReturnStmt>(parent))
        return false;
      if (llvm::isa<clang::MaterializeTemporaryExpr,
                    clang::CXXBindTemporaryExpr, clang::ExprWithCleanups>(
              parent))
        return true;
      return false;
    }
    return false;
  }

  /// Whether `list` makes all bytes of a union zero: its one value is zero, and
  /// what follows a smaller member is cleared (by Clang, in C).
  [[nodiscard]] bool clearsUnion(const clang::InitListExpr &list) const {
    const clang::FieldDecl *chosen = list.getInitializedFieldInUnion();
    const clang::Expr *stored = list.getInit(0)->IgnoreParenImpCasts();
    const auto *integer = llvm::dyn_cast<clang::IntegerLiteral>(stored);
    const auto *real = llvm::dyn_cast<clang::FloatingLiteral>(stored);
    const auto *truth = llvm::dyn_cast<clang::CXXBoolLiteralExpr>(stored);
    const bool zero = (integer != nullptr && integer->getValue().isZero()) ||
                      (real != nullptr && real->getValue().isPosZero()) ||
                      (truth != nullptr && !truth->getValue()) ||
                      (chosen->getType()->isPointerType() &&
                       stored->isNullPointerConstant(
                           ast, clang::Expr::NPC_ValueDependentIsNull) !=
                           clang::Expr::NPCK_NotNull);
    return zero && (!ast.getLangOpts().CPlusPlus ||
                    ast.getTypeSizeInChars(chosen->getType()) ==
                        ast.getTypeSizeInChars(list.getType()));
  }

  /// §3.2: an initializer of a struct with a tagged union sets the tag to a
  /// constant that the member it initializes is for.
  void agrees(const clang::InitListExpr &list) {
    if (!lists.insert(&list).second)
      return;
    const clang::RecordDecl *record = list.getType()->getAsRecordDecl();
    if (record == nullptr || record->isUnion() ||
        record->getDefinition() == nullptr)
      return;
    std::vector<const clang::FieldDecl *> fields;
    for (const clang::FieldDecl *each : record->getDefinition()->fields())
      fields.push_back(each);
    const auto initOf =
        [&](const clang::FieldDecl *field) -> const clang::Expr * {
      for (std::size_t i = 0; i < fields.size(); ++i)
        if (fields[i] == field && i < list.getNumInits())
          return list.getInit(static_cast<unsigned>(i));
      return nullptr;
    };
    for (const clang::FieldDecl *field : fields) {
      const auto tagged = taggedUnion(*field);
      if (!tagged || !tagged->problem.empty())
        continue;
      const clang::Expr *init = initOf(field);
      const auto *payload = llvm::dyn_cast_or_null<clang::InitListExpr>(
          init != nullptr ? init->IgnoreParenImpCasts() : nullptr);
      // A union given whole (`.u = v`) has a member no tag was checked
      // for: `v`'s bytes may be another member's.
      if (init != nullptr && payload == nullptr &&
          !llvm::isa<clang::ImplicitValueInitExpr>(init)) {
        report(init->getExprLoc(), "union-pointer",
               named(*field) +
                   " is initialized as a whole union, whose member '" +
                   tagged->tagName + "' does not say",
               "initialize one member, '" +
                   (field->isAnonymousStructOrUnion()
                        ? std::string()
                        : "." + field->getNameAsString()) +
                   ".<member> = …', with a value of '" + tagged->tagName +
                   "' it is for");
        continue;
      }
      const clang::FieldDecl *chosen =
          payload != nullptr ? payload->getInitializedFieldInUnion() : nullptr;
      if (chosen == nullptr || payload->getNumInits() == 0 ||
          llvm::isa<clang::ImplicitValueInitExpr>(payload->getInit(0)))
        continue;
      // Amendment 55: `{NUMBER, {0}}`, `{tag, {0}}`: all bytes of the union are
      // zero, as after a store of the tag, which is good for each member.
      if (clearsUnion(*payload))
        continue;
      const clang::Expr *tagInit = initOf(tagged->tag);
      std::uint64_t value = 0;
      if (tagInit != nullptr &&
          !llvm::isa<clang::ImplicitValueInitExpr>(tagInit)) {
        clang::Expr::EvalResult result;
        if (!tagInit->EvaluateAsInt(result, ast)) {
          report(tagInit->getExprLoc(), "union-pointer",
                 "'" + tagged->tagName + "' is not a constant where '" +
                     memberName(*chosen) + "' is initialized",
                 "initialize the tag with the constant the member is for, or "
                 "assign both after");
          continue;
        }
        value = result.Val.getInt().getZExtValue() & tagged->mask;
      }
      // (`{.type = NIL, .as = {.number = 0}}`: no member is for that value of
      // the tag, so nothing reads the bytes before a store of the tag clears
      // them. An owner there would be lost.)
      if (!chosen->getType()->isPointerType() &&
          !chosen->getType()->isRecordType() &&
          llvm::none_of(tagged->when, [&](const auto &each) {
            return llvm::is_contained(each.second, value);
          }))
        continue;
      const auto values = tagged->when.find(chosen);
      if (values == tagged->when.end() ||
          !llvm::is_contained(values->second, value))
        report(payload->getInit(0)->getExprLoc(), "union-pointer",
               "'" + memberName(*chosen) + "' is initialized while '" +
                   tagged->tagName + "' is " + std::to_string(value),
               "initialize '" + tagged->tagName + "' with a value '" +
                   memberName(*chosen) + "' is for");
    }
  }

  /// The tagged union's member access an lvalue goes through, if any.
  static const clang::MemberExpr *throughMember(const clang::Expr &lvalue) {
    const clang::Expr *at = lvalue.IgnoreParenImpCasts();
    while (true) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(at);
      if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(at);
          subscript != nullptr && subscript->getBase()
                                      ->IgnoreParenImpCasts()
                                      ->getType()
                                      ->isArrayType()) {
        at = subscript->getBase()->IgnoreParenImpCasts();
        continue;
      }
      if (member == nullptr)
        return nullptr;
      if (unionAccess(*member) != nullptr)
        return member;
      if (member->isArrow())
        return nullptr;
      at = member->getBase()->IgnoreParenImpCasts();
    }
  }

  /// The variable, and the tagged union field, of a store to a member of
  /// `x->u` or `x.u` for a local or parameter `x`.
  struct Store {
    const clang::ValueDecl *base = nullptr;
    const clang::FieldDecl *unionField = nullptr;
    const clang::FieldDecl *member = nullptr;
    const clang::FieldDecl *tag = nullptr;
    clang::SourceLocation at;
    const clang::Stmt *statement = nullptr;
    /// What is stored.
    const clang::Expr *value = nullptr;
    /// A store of null or zero: what a clear of the member writes.
    bool clears = false;
  };
  static std::optional<Store> storeOf(const clang::Stmt *statement) {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
    if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
      return std::nullopt;
    const auto *target =
        llvm::dyn_cast<clang::MemberExpr>(assign->getLHS()->IgnoreParens());
    if (target == nullptr)
      return std::nullopt;
    const auto baseOf =
        [](const clang::Expr *base) -> const clang::ValueDecl * {
      if (const auto *named =
              llvm::dyn_cast<clang::DeclRefExpr>(base->IgnoreParenImpCasts()))
        return named->getDecl();
      return nullptr;
    };
    Store out;
    out.at = target->getMemberLoc();
    out.statement = statement;
    out.value = assign->getRHS();
    out.clears = assign->getRHS()->isNullPointerConstant(
                     target->getMemberDecl()->getASTContext(),
                     clang::Expr::NPC_ValueDependentIsNotNull) !=
                 clang::Expr::NPCK_NotNull;
    if (const clang::MemberExpr *member = throughMember(*target)) {
      const auto *field = llvm::cast<clang::MemberExpr>(
          member->getBase()->IgnoreParenImpCasts());
      out.unionField = llvm::cast<clang::FieldDecl>(field->getMemberDecl());
      out.member = llvm::cast<clang::FieldDecl>(member->getMemberDecl());
      out.base = baseOf(field->getBase());
      return out.base != nullptr ? std::optional(out) : std::nullopt;
    }
    if (const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(target->getMemberDecl())) {
      out.tag = field;
      out.unionField = tagOf(*field);
      out.base = baseOf(target->getBase());
      return out.base != nullptr && out.unionField != nullptr
                 ? std::optional(out)
                 : std::nullopt;
    }
    return std::nullopt;
  }

  /// The certain fix: the tag's store, moved before the member's.
  void tagFirst(const Store &member, const Store &tag) {
    if (fixes == nullptr)
      return;
    const clang::SourceManager &sources = ast.getSourceManager();
    const clang::SourceLocation begin =
        sources.getFileLoc(tag.statement->getBeginLoc());
    const clang::SourceLocation last =
        sources.getFileLoc(tag.statement->getEndLoc());
    if (begin.isInvalid() || last.isInvalid())
      return;
    // Through the statement's `;`.
    const std::optional<clang::Token> semicolon =
        clang::Lexer::findNextToken(last, sources, ast.getLangOpts());
    if (!semicolon || !semicolon->is(clang::tok::semi))
      return;
    const clang::SourceLocation end = semicolon->getEndLoc();
    const std::string text =
        sourceText(clang::CharSourceRange::getCharRange(begin, end), sources,
                   ast.getLangOpts())
            .str();
    // The tag's line goes, with its indentation and its end; it is written
    // again on a line of its own before the member's, indented as that is.
    bool invalid = false;
    const llvm::StringRef buffer =
        sources.getBufferData(sources.getFileID(begin), &invalid);
    if (invalid)
      return;
    unsigned from = sources.getFileOffset(begin);
    unsigned to = sources.getFileOffset(end);
    while (from > 0 && (buffer[from - 1] == ' ' || buffer[from - 1] == '\t'))
      --from;
    const bool wholeLine = (from == 0 || buffer[from - 1] == '\n') &&
                           to < buffer.size() && buffer[to] == '\n';
    if (wholeLine)
      ++to;
    else
      from = sources.getFileOffset(begin);
    const clang::SourceLocation memberAt =
        sources.getFileLoc(member.statement->getBeginLoc());
    unsigned indentFrom = sources.getFileOffset(memberAt);
    while (indentFrom > 0 &&
           (buffer[indentFrom - 1] == ' ' || buffer[indentFrom - 1] == '\t'))
      --indentFrom;
    const std::string indent =
        buffer.substr(indentFrom, sources.getFileOffset(memberAt) - indentFrom)
            .str();
    Want wanted;
    wanted.kind = Want::Kind::Write;
    wanted.level = "certain";
    wanted.aspect = "order";
    wanted.fact = "tag-first";
    wanted.removal = clang::CharSourceRange::getCharRange(
        sources.getComposedLoc(sources.getFileID(begin), from),
        sources.getComposedLoc(sources.getFileID(begin), to));
    wanted.insertions.emplace_back(memberAt, text + "\n" + indent);
    wanted.description = "set '" + tag.tag->getNameAsString() + "' first";
    fixes->want(member.at, std::move(wanted));
  }

  /// Whether control leaves the block at `statement`, never reaching the
  /// one after it.
  static bool leaves(const clang::Stmt &statement) {
    if (llvm::isa<clang::ReturnStmt, clang::BreakStmt, clang::ContinueStmt,
                  clang::GotoStmt, clang::IndirectGotoStmt>(statement))
      return true;
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(&statement))
      return !block->body_empty() && leaves(*block->body_back());
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&statement))
      return branch->getElse() != nullptr && leaves(*branch->getThen()) &&
             leaves(*branch->getElse());
    const auto *expression = llvm::dyn_cast<clang::Expr>(&statement);
    const auto *call =
        expression != nullptr
            ? llvm::dyn_cast<clang::CallExpr>(expression->IgnoreParenImpCasts())
            : nullptr;
    const clang::FunctionDecl *callee =
        call != nullptr ? call->getDirectCallee() : nullptr;
    return callee != nullptr && neverReturns(*callee);
  }

  /// Whether `variable` is given another value somewhere in `statement`, so
  /// that it names another object after it.
  static bool assigns(const clang::Stmt *statement,
                      const clang::ValueDecl *variable) {
    if (statement == nullptr)
      return false;
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
        assign != nullptr && assign->isAssignmentOp())
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
              assign->getLHS()->IgnoreParens());
          named != nullptr && named->getDecl() == variable)
        return true;
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(statement);
        unary != nullptr && (unary->isIncrementDecrementOp() ||
                             unary->getOpcode() == clang::UO_AddrOf))
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
              unary->getSubExpr()->IgnoreParens());
          named != nullptr && named->getDecl() == variable)
        return true;
    return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
      return assigns(child, variable);
    });
  }

  /// §3.2: a member stored before the store of the tag it is for, in one
  /// run of statements: the tag's store would clear it. Only a store that
  /// control reaches straight from the member's counts, of the same object
  /// (another case of a `switch` builds another value, and an object given
  /// a new kind later was stored under its old one).
  void memberBeforeTag(const clang::CompoundStmt &block) {
    std::vector<Store> pending;
    std::vector<Store> tags;
    for (const clang::Stmt *statement : block.body()) {
      // Control comes to a label from elsewhere too: a run ends there.
      while (const auto *label = llvm::dyn_cast<clang::SwitchCase>(statement)) {
        pending.clear();
        tags.clear();
        statement = label->getSubStmt();
      }
      while (const auto *label = llvm::dyn_cast<clang::LabelStmt>(statement)) {
        pending.clear();
        tags.clear();
        statement = label->getSubStmt();
      }
      if (leaves(*statement)) {
        pending.clear();
        tags.clear();
        continue;
      }
      const auto store = storeOf(statement);
      if (!store) {
        const auto another = [&](const Store &each) {
          return assigns(statement, each.base);
        };
        std::erase_if(pending, another);
        std::erase_if(tags, another);
        continue;
      }
      // (A tag is of each union that names it.)
      const auto tagField = [](const Store &each) {
        return each.tag != nullptr ? each.tag
                                   : taggedUnion(*each.unionField)->tag;
      };
      const auto sameUnion = [&](const Store &each) {
        return each.base == store->base && tagField(each) == tagField(*store);
      };
      if (store->tag == nullptr) {
        // (A member stored after its tag in the block is the member the tag
        // was set for.)
        if (!store->clears && llvm::none_of(tags, sameUnion))
          pending.push_back(*store);
        continue;
      }
      tags.push_back(*store);
      clang::Expr::EvalResult result;
      const bool constant = store->value->EvaluateAsInt(result, ast);
      bool moved = false;
      for (const Store &member : pending) {
        if (!sameUnion(member))
          continue;
        const auto tagged = taggedUnion(*member.unionField);
        if (constant && tagged) {
          const auto values = tagged->when.find(member.member);
          if (values != tagged->when.end() &&
              !llvm::is_contained(values->second,
                                  result.Val.getInt().getZExtValue() &
                                      tagged->mask))
            continue;
          // (What a tag that is not constant is computed from may not be
          // there yet where the member is stored. The first member's fix
          // puts the tag before the others too.)
          if (!moved)
            tagFirst(member, *store);
          moved = true;
        }
        report(member.at, "union-pointer",
               "'" + memberName(*member.member) + "' is stored before '" +
                   store->tag->getNameAsString() +
                   "' is set, and the store of '" +
                   store->tag->getNameAsString() + "' clears it",
               "fix: set '" + store->tag->getNameAsString() + "' first");
      }
      std::erase_if(pending, sameUnion);
    }
  }
};

} // namespace

void checkTaggedUnions(clang::ASTContext &ast,
                       const clang::FunctionDecl &function,
                       const TypeRuleReport &report, FixPlanner *fixes) {
  if (function.getBody() == nullptr)
    return;
  UnionRules rules(ast, report, fixes);
  rules.TraverseStmt(function.getBody());
}

void checkTaggedExpression(clang::ASTContext &ast, const clang::Stmt &statement,
                           const TypeRuleReport &report) {
  UnionRules rules(ast, report, nullptr);
  // (The visitor takes what it reads by pointers that are not `const`; it
  // changes nothing.)
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
  rules.TraverseStmt(const_cast<clang::Stmt *>(&statement));
}

void checkTaggedRecord(const clang::RecordDecl &record,
                       const TypeRuleReport &report) {
  for (const clang::FieldDecl *field : record.fields())
    if (const auto tagged = taggedUnion(*field);
        tagged && !tagged->problem.empty())
      report(field->getLocation(), "bad-annotation", tagged->problem,
             "the tag is an integer field of the same struct, and each "
             "member that holds a pointer says the values it is for");
}

bool taggedMember(const clang::MemberExpr &member) {
  return unionAccess(member) != nullptr;
}

/// `record` is of a system header.
static bool ofSystem(const clang::RecordDecl &record) {
  return record.getASTContext().getSourceManager().isInSystemHeader(
      record.getLocation());
}

bool untaggedUnion(const clang::RecordDecl &record) {
  const clang::RecordDecl *definition = record.getDefinition();
  if (definition == nullptr || !definition->isUnion())
    return false;
  const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(definition);
  // (The unions inside the C++ library's classes are read by its code.)
  return annotation(*definition, TaggedByAnnotation) == nullptr &&
         (cxx == nullptr ||
          (cxx->hasTrivialDestructor() &&
           (!ofSystem(*cxx) ||
            cxx->getEnclosingNamespaceContext()->isTranslationUnit())));
}

bool systemUnion(const clang::RecordDecl &record) {
  return ofSystem(record) && untaggedUnion(record);
}

/// RFC 0061 amendment 107: the tag of the union `record`, `of->kind`, where
/// the struct that it is in has no field that could be one and refers to one
/// object that has: what it names, and the struct.
static std::optional<std::pair<std::string, const clang::RecordDecl *>>
tagElsewhere(const clang::RecordDecl &record) {
  const auto *outer =
      llvm::dyn_cast_or_null<clang::RecordDecl>(record.getLexicalParent());
  if (outer == nullptr || outer->isUnion() || !outer->isCompleteDefinition())
    return std::nullopt;
  const auto tells = [](const clang::FieldDecl *field) {
    return field->getType()->isEnumeralType();
  };
  const clang::FieldDecl *through = nullptr;
  const clang::FieldDecl *tag = nullptr;
  for (const clang::FieldDecl *field : outer->fields()) {
    if (field->getType()->isIntegralOrEnumerationType())
      return std::nullopt;
    const clang::QualType type = field->getType();
    const clang::RecordDecl *other =
        type->isPointerType() ? type->getPointeeType()->getAsRecordDecl()
                              : nullptr;
    other = other == nullptr ? nullptr : other->getDefinition();
    if (other == nullptr || llvm::count_if(other->fields(), tells) != 1)
      continue;
    if (through != nullptr)
      return std::nullopt;
    through = field;
    tag = *llvm::find_if(other->fields(), tells);
  }
  if (through == nullptr)
    return std::nullopt;
  return std::pair(through->getNameAsString() + "->" + tag->getNameAsString(),
                   outer);
}

std::string untaggedNote(const clang::RecordDecl &record,
                         const clang::ASTContext &ast, llvm::StringRef tag) {
  if (const auto elsewhere = tag.empty() && !ofSystem(record)
                                 ? tagElsewhere(record)
                                 : std::nullopt)
    return "if '" + elsewhere->first +
           "' tells which member is live, keep a copy of it in '" +
           shownType(ast.getCanonicalTagType(elsewhere->second), ast) +
           "', beside the union: 'WEAVEC_TAGGED_BY(" +
           llvm::StringRef(elsewhere->first).rsplit('>').second.str() +
           ")' names a field of the same struct, and 'WEAVEC_WHEN(…)' on the "
           "members its values";
  if (!ofSystem(record))
    return "say which field tells which member is live: 'WEAVEC_TAGGED_BY(" +
           (tag.empty() ? std::string("<tag>") : tag.str()) +
           ")' on the union and 'WEAVEC_WHEN(…)' on its members" +
           (ast.getLangOpts().CPlusPlus ? ", or use a 'std::variant'" : "");
  // (`epoll_data_t`, `union sigval`: the system gives back what the program
  // stored.)
  const clang::FieldDecl *widest = nullptr;
  for (const clang::FieldDecl *field : record.getDefinition()->fields())
    if (field->getType()->isIntegerType() &&
        (widest == nullptr || ast.getTypeSize(field->getType()) >
                                  ast.getTypeSize(widest->getType())))
      widest = field;
  return widest == nullptr
             ? std::string("nothing in the header says which member is live: "
                           "read it in a function that is not safe "
                           "(WEAVEC_GUARDED)")
             : "keep the objects in an array or a table, and store the index "
               "of one in '" +
                   widest->getName().str() + "', which holds no pointer";
}

} // namespace weavec::frontend

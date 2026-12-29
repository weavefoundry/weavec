//===- SafeIterators.cpp - Iterators that may be the end ------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0074. The iterator of a list, a map or a set holds a pointer to a node's
// links, and reading through it converts that to the node with the value. The
// end is links alone, in the container's own object: what follows them is not a
// value but whatever the program put there. No guard sees it, so a safe
// function asks the runtime whether a node is at the address.
//
// The library's code says where its nodes are. `operator*` of such an iterator
// returns a part of `static_cast<Node *>(links)`, whatever the library calls
// it, and the node's last member is the value.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"
#include "SafeTypes.h"
#include "weavec/Frontend/SafeCheck.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Mangle.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Analysis/CFG.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/Path.h"

#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace weavec::frontend {

namespace rule {
constexpr llvm::StringLiteral IteratorEnd = "iterator-end";
} // namespace rule

namespace {

/// The nodes that the functions of the library's iterators give the values of.
class NodeFinder {
public:
  explicit NodeFinder(clang::ASTContext &ast) : ast(ast) {}

  struct Node {
    clang::QualType type;
    std::uint64_t offset = 0; ///< Of the value, in the node.
    std::uint64_t bytes = 0;  ///< Of the value.
  };

  /// The node whose value `function`, `operator*` or `operator->`, returns.
  [[nodiscard]] std::optional<Node>
  nodeOf(const clang::FunctionDecl &function) const {
    // (A reference to a pointer is to the pointer.)
    const clang::QualType result = function.getReturnType();
    const clang::QualType value = result->isReferenceType()
                                      ? result.getNonReferenceType()
                                            .getCanonicalType()
                                            .getUnqualifiedType()
                                      : named(result);
    const clang::QualType node = returned(function, 0);
    if (node.isNull() || value->isIncompleteType() || value->isVoidType())
      return std::nullopt;
    const clang::CXXRecordDecl *record = node->getAsCXXRecordDecl();
    record = record != nullptr ? record->getDefinition() : nullptr;
    if (record == nullptr || record->isInvalidDecl() || record->field_empty())
      return std::nullopt;
    // (A `std::optional` converts itself to a base that holds its value.)
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function)) {
      const clang::CXXRecordDecl &object = *method->getParent();
      if (record->getCanonicalDecl() == object.getCanonicalDecl() ||
          record->isDerivedFrom(&object) || object.isDerivedFrom(record))
        return std::nullopt;
    }
    const clang::FieldDecl *last = nullptr;
    for (const clang::FieldDecl *field : record->fields())
      last = field;
    const auto bytes = [&](clang::QualType type) {
      return static_cast<std::uint64_t>(
          ast.getTypeSizeInChars(type).getQuantity());
    };
    if (bytes(last->getType()) != bytes(value))
      return std::nullopt;
    return Node{.type = node,
                .offset = ast.getASTRecordLayout(record).getFieldOffset(
                              last->getFieldIndex()) /
                          ast.getCharWidth(),
                .bytes = bytes(value)};
  }

  /// The type of what a pointer or a reference of `type` is to.
  static clang::QualType named(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    return type.getCanonicalType().getUnqualifiedType();
  }

private:
  clang::ASTContext &ast;
  static constexpr unsigned Deepest = 8;

  /// The class that the function's result is converted down to on its way.
  [[nodiscard]] static clang::QualType
  returned(const clang::FunctionDecl &function, unsigned depth) {
    const clang::FunctionDecl *defined = nullptr;
    if (depth > Deepest || !isLibrary(function) || !function.hasBody(defined))
      return {};
    const auto *body =
        llvm::dyn_cast_or_null<clang::CompoundStmt>(defined->getBody());
    if (body == nullptr || body->body_empty())
      return {};
    const auto *last = llvm::dyn_cast<clang::ReturnStmt>(body->body_back());
    if (last == nullptr || last->getRetValue() == nullptr)
      return {};
    const clang::QualType found = converted(*last->getRetValue(), depth);
    // (`static_cast<Derived *>(this)`, in a base that is written for what
    // derives from it, as `std::shared_ptr` has one: the object itself.)
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(defined);
    const clang::CXXRecordDecl *record =
        found.isNull() ? nullptr : found->getAsCXXRecordDecl();
    if (method != nullptr && record != nullptr && record->hasDefinition() &&
        (method->getOverloadedOperator() == clang::OO_Star ||
         method->getOverloadedOperator() == clang::OO_Arrow) &&
        record->isDerivedFrom(method->getParent()))
      return {};
    return found;
  }

  [[nodiscard]] static clang::QualType converted(const clang::Expr &expression,
                                                 unsigned depth) {
    const clang::Expr *value = expression.IgnoreParens();
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(value)) {
      if (cast->getCastKind() == clang::CK_BaseToDerived)
        return named(cast->getType());
      return converted(*cast->getSubExpr(), depth);
    }
    if (const auto *cleanups = llvm::dyn_cast<clang::FullExpr>(value))
      return converted(*cleanups->getSubExpr(), depth);
    if (const auto *made =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(value))
      return converted(*made->getSubExpr(), depth);
    if (const auto *of = llvm::dyn_cast<clang::UnaryOperator>(value))
      return of->getOpcode() == clang::UO_Deref ||
                     of->getOpcode() == clang::UO_AddrOf
                 ? converted(*of->getSubExpr(), depth)
                 : clang::QualType();
    // (`node->__value_`, as older versions of libc++ have it.)
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(value))
      return llvm::isa<clang::FieldDecl>(member->getMemberDecl())
                 ? converted(*member->getBase(), depth)
                 : clang::QualType();
    // (libc++ converts a null pointer to one.)
    if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(value))
      return converted(*either->getTrueExpr(), depth);
    const auto *call = llvm::dyn_cast<clang::CallExpr>(value);
    const clang::FunctionDecl *callee =
        call != nullptr ? call->getDirectCallee() : nullptr;
    if (callee == nullptr)
      return {};
    if (const clang::QualType found = returned(*callee, depth + 1);
        !found.isNull())
      return found;
    // `node->value()`, and what only passes its argument on.
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call))
      return member->getNumArgs() == 0 &&
                     member->getImplicitObjectArgument() != nullptr
                 ? converted(*member->getImplicitObjectArgument(), depth)
                 : clang::QualType();
    return call->getNumArgs() == 1 && named(call->getArg(0)->getType()) ==
                                          named(callee->getReturnType())
               ? converted(*call->getArg(0), depth)
               : clang::QualType();
  }
};

/// The iterators of the unit's containers whose nodes an allocator of the
/// program's own may put anywhere.
class OtherAllocators {
public:
  explicit OtherAllocators(clang::ASTContext &ast) : ast(ast) {}

  [[nodiscard]] bool gives(clang::QualType iterator) {
    if (!looked) {
      looked = true;
      look(*ast.getTranslationUnitDecl());
    }
    return iterators.contains(iterator.getCanonicalType().getTypePtr());
  }

private:
  clang::ASTContext &ast;
  bool looked = false;
  llvm::DenseSet<const clang::Type *> iterators;

  /// The type that `record` names `name`.
  clang::QualType memberType(const clang::CXXRecordDecl &record,
                             llvm::StringRef name) {
    for (const clang::NamedDecl *each : record.lookup(&ast.Idents.get(name)))
      if (const auto *type = llvm::dyn_cast<clang::TypeDecl>(each))
        return ast.getTypeDeclType(type).getCanonicalType();
    return {};
  }

  void look(const clang::DeclContext &context) {
    for (const clang::Decl *each : context.decls()) {
      if (const auto *space = llvm::dyn_cast<clang::NamespaceDecl>(each)) {
        look(*space);
        continue;
      }
      const auto *found = llvm::dyn_cast<clang::ClassTemplateDecl>(each);
      if (found == nullptr || !isLibrary(*found) ||
          !found->isThisDeclarationADefinition())
        continue;
      for (const clang::ClassTemplateSpecializationDecl *made :
           found->specializations()) {
        if (!made->hasDefinition())
          continue;
        const clang::CXXRecordDecl &record = *made->getDefinition();
        const clang::QualType allocator = memberType(record, "allocator_type");
        if (allocator.isNull() || CxxKinds::tableIs(allocator, "heap"))
          continue;
        for (const llvm::StringRef name : {"iterator", "const_iterator"})
          if (const clang::QualType type = memberType(record, name);
              !type.isNull())
            iterators.insert(type.getTypePtr());
      }
    }
  }
};

/// The calls of `operator*` and `operator->` of the library's iterators, and
/// the library's functions that a body calls.
class Reads final : public clang::RecursiveASTVisitor<Reads> {
public:
  Reads(llvm::function_ref<void(const clang::CXXMethodDecl &)> read,
        llvm::function_ref<void(const clang::FunctionDecl &)> called)
      : read(read), called(called) {}
  // NOLINTNEXTLINE(readability-identifier-naming)
  static bool shouldVisitImplicitCode() { return true; }
  // NOLINTNEXTLINE(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *function = call->getDirectCallee();
    if (function == nullptr || !isLibrary(*function))
      return true;
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(function);
        method != nullptr && method->param_empty() &&
        (method->getOverloadedOperator() == clang::OO_Star ||
         method->getOverloadedOperator() == clang::OO_Arrow))
      read(*method);
    called(*function);
    return true;
  }
  // NOLINTNEXTLINE(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *made) {
    if (isLibrary(*made->getConstructor()))
      called(*made->getConstructor());
    return true;
  }

private:
  llvm::function_ref<void(const clang::CXXMethodDecl &)> read;
  llvm::function_ref<void(const clang::FunctionDecl &)> called;
};

} // namespace

namespace {

/// Where an iterator is, in its container.
struct Where {
  enum class Kind : std::uint8_t {
    Unknown,
    Element, ///< At an element: a comparison showed it, or what gave it.
    Maybe,   ///< At an element or at the end; nothing was asked yet.
    End,     ///< At the end.
  };
  Kind kind = Kind::Unknown;
  /// What names the end of its container; empty where nothing does.
  std::string end;
  /// The variables that `end` reads.
  llvm::SmallVector<const clang::VarDecl *, 1> read;
  /// Whether nothing but those variables decides which container it is, and
  /// `stale-borrow` rejects a use after that changed.
  bool firm = true;
  /// Whether it is at an element of that container or at its end, and nowhere
  /// else: no step went past the end.
  bool inside = false;
  /// The call that gave it, and the container's end, for the message.
  const clang::Expr *from = nullptr;
  std::string shown;

  bool operator==(const Where &other) const {
    return kind == other.kind && end == other.end && firm == other.firm &&
           inside == other.inside;
  }
};

/// Which locals of a function are changed after their declaration, and which
/// of them others may change.
class Changes final : public clang::RecursiveASTVisitor<Changes> {
public:
  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitUnaryOperator(clang::UnaryOperator *op) {
    if (op->getOpcode() == clang::UO_AddrOf)
      add(op->getSubExpr(), loose);
    else if (op->isIncrementDecrementOp())
      add(op->getSubExpr(), changed);
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->isAssignmentOp())
      add(op->getLHS(), changed);
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    const auto *method = llvm::dyn_cast_or_null<clang::CXXMethodDecl>(callee);
    const bool object = method != nullptr && objectArguments(*call) != 0;
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (object && i == 0) {
        if (!method->isConst())
          add(call->getArg(0), changed);
        continue;
      }
      const unsigned index = object ? i - 1 : i;
      if (callee == nullptr || index >= callee->getNumParams() ||
          mayChange(callee->getParamDecl(index)->getType()))
        // (A function of the program may keep the reference.)
        add(call->getArg(i),
            callee != nullptr && isLibrary(*callee) ? changed : loose);
    }
    return true;
  }
  bool VisitCXXMemberCallExpr(clang::CXXMemberCallExpr *call) {
    if (const clang::CXXMethodDecl *method = call->getMethodDecl();
        call->getImplicitObjectArgument() != nullptr &&
        (method == nullptr || !method->isConst()))
      add(call->getImplicitObjectArgument(), changed);
    return true;
  }
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *made) {
    const clang::CXXConstructorDecl *constructor = made->getConstructor();
    for (unsigned i = 0; i < made->getNumArgs(); ++i)
      if (i >= constructor->getNumParams() ||
          mayChange(constructor->getParamDecl(i)->getType()))
        add(made->getArg(i), loose);
    return true;
  }
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (variable->getInit() != nullptr && mayChange(variable->getType()))
      add(variable->getInit(), loose);
    return true;
  }
  bool VisitLambdaExpr(clang::LambdaExpr *lambda) {
    for (const clang::LambdaCapture &capture : lambda->captures())
      if (capture.capturesVariable() &&
          capture.getCaptureKind() == clang::LCK_ByRef)
        if (const auto *variable =
                llvm::dyn_cast<clang::VarDecl>(capture.getCapturedVar()))
          loose.insert(variable);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  [[nodiscard]] bool isLoose(const clang::VarDecl *variable) const {
    return loose.contains(variable);
  }
  [[nodiscard]] bool stays(const clang::VarDecl *variable) const {
    return !loose.contains(variable) && !changed.contains(variable);
  }

private:
  llvm::DenseSet<const clang::VarDecl *> changed;
  llvm::DenseSet<const clang::VarDecl *> loose;

  static bool mayChange(clang::QualType type) {
    return type->isLValueReferenceType() &&
           !type->getPointeeType().isConstQualified();
  }
  static void add(const clang::Expr *expression,
                  llvm::DenseSet<const clang::VarDecl *> &into) {
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
            expression->IgnoreParenImpCasts()))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(named->getDecl()))
        into.insert(variable);
  }
};

using EndReport = std::function<void(clang::SourceLocation, llvm::StringRef,
                                     llvm::StringRef, llvm::StringRef)>;

using ElementReport = std::function<void(const clang::FunctionDecl &,
                                         const clang::CallExpr &, bool)>;

/// RFC 0074 §1 and §2, for one body.
class IteratorFlow {
public:
  IteratorFlow(clang::ASTContext &ast, const clang::FunctionDecl &function,
               const clang::Stmt &body, const EndReport &report,
               const ElementReport &atElement)
      : ast(ast), function(function), body(body), report(report),
        atElement(atElement) {}

  void run() {
    // The visitor takes what it walks as changeable; it changes nothing.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto *walked = const_cast<clang::Stmt *>(&body);
    changes.TraverseStmt(walked);
    clang::CFG::BuildOptions options;
    options.setAllAlwaysAdd();
    const std::unique_ptr<clang::CFG> graph =
        clang::CFG::buildCFG(&function, walked, &ast, options);
    if (graph == nullptr)
      return;
    const unsigned count = graph->getNumBlockIDs();
    std::vector<std::optional<State>> in(count);
    std::vector<const clang::CFGBlock *> order;
    std::vector<unsigned> rank(count, 0);
    for (const clang::CFGBlock *block :
         llvm::ReversePostOrderTraversal<const clang::CFG *>(graph.get())) {
      rank[block->getBlockID()] = static_cast<unsigned>(order.size());
      order.push_back(block);
    }
    in[graph->getEntry().getBlockID()] = State();
    std::set<unsigned> work{0};
    unsigned steps = 0;
    while (!work.empty()) {
      if (++steps > 64 * (count + 4))
        return;
      const clang::CFGBlock *block = order[*work.begin()];
      work.erase(work.begin());
      State out = *in[block->getBlockID()];
      transfer(*block, out);
      unsigned way = 0;
      for (const clang::CFGBlock::AdjacentBlock &adjacent : block->succs()) {
        const clang::CFGBlock *next = adjacent.getReachableBlock();
        const bool first = way++ == 0;
        if (next == nullptr)
          continue;
        State left = out;
        if (block->succ_size() == 2 &&
            !llvm::isa_and_nonnull<clang::SwitchStmt, clang::CXXTryStmt>(
                block->getTerminatorStmt()))
          if (const clang::Expr *asked = block->getLastCondition())
            refine(*asked, first, left);
        std::optional<State> &into = in[next->getBlockID()];
        if (!into) {
          into = std::move(left);
          work.insert(rank[next->getBlockID()]);
        } else if (join(*into, left)) {
          work.insert(rank[next->getBlockID()]);
        }
      }
    }
    emit = true;
    for (const clang::CFGBlock *block : order)
      if (const std::optional<State> &before = in[block->getBlockID()]) {
        State out = *before;
        transfer(*block, out);
      }
  }

private:
  using State = std::map<const clang::VarDecl *, Where>;

  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  const clang::Stmt &body;
  const EndReport &report;
  const ElementReport &atElement;
  Changes changes;
  bool emit = false;
  /// What the calls of the current block gave.
  llvm::DenseMap<const clang::Expr *, Where> given;

  static const core::LibrarySpec &table() {
    return core::LibrarySpec::shipped();
  }

  /// The name that the table has for what `call` calls: a function, or a
  /// function object of the library (`std::ranges::find`).
  static std::string functionOf(const clang::CallExpr &call) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || !isLibrary(*callee))
      return {};
    if (const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&call)) {
      const auto *object = op->getOperator() == clang::OO_Call
                               ? llvm::dyn_cast<clang::DeclRefExpr>(
                                     op->getArg(0)->IgnoreParenImpCasts())
                               : nullptr;
      return object != nullptr ? CxxKinds::qualifiedName(*object->getDecl())
                               : std::string();
    }
    return llvm::isa<clang::CXXMethodDecl>(callee)
               ? std::string()
               : CxxKinds::qualifiedName(*callee);
  }

  static const clang::Expr *strip(const clang::Expr *expression) {
    while (true) {
      expression = expression->IgnoreParenImpCasts();
      if (const auto *whole = llvm::dyn_cast<clang::FullExpr>(expression)) {
        expression = whole->getSubExpr();
      } else if (const auto *made =
                     llvm::dyn_cast<clang::MaterializeTemporaryExpr>(
                         expression)) {
        expression = made->getSubExpr();
      } else if (const auto *bound =
                     llvm::dyn_cast<clang::CXXBindTemporaryExpr>(expression)) {
        expression = bound->getSubExpr();
      } else if (const auto *converted =
                     llvm::dyn_cast<clang::CXXConstructExpr>(expression);
                 converted != nullptr && converted->getNumArgs() == 1 &&
                 isLibrary(*converted->getConstructor()) &&
                 iterator(converted->getType()) &&
                 iterator(converted->getArg(0)->getType())) {
        // (An iterator's copy, or a `const_iterator` of an `iterator`.)
        expression = converted->getArg(0);
      } else {
        return expression;
      }
    }
  }

  /// Whether `type` is a pointer, or a class of the library with `operator*`.
  static bool iterator(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      return true;
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    record = record != nullptr ? record->getDefinition() : nullptr;
    return record != nullptr && isLibrary(*record) &&
           !record
                ->lookup(
                    record->getASTContext().DeclarationNames.getCXXOperatorName(
                        clang::OO_PlusPlus))
                .empty();
  }

  /// The local that `expression` names, whose changes this function shows.
  [[nodiscard]] const clang::VarDecl *
  localOf(const clang::Expr *expression) const {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(strip(expression));
    const auto *variable =
        named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                         : nullptr;
    return variable != nullptr && variable->hasLocalStorage() &&
                   !variable->getType()->isReferenceType() &&
                   variable->getDeclContext() == &function &&
                   !changes.isLoose(variable)
               ? variable
               : nullptr;
  }

  /// Names the place `expression`, into `where`; whether it has a name.
  bool name(const clang::Expr *expression, Where &where) const {
    expression = expression->IgnoreParenImpCasts();
    // (What is in an object of an aliased class changes unseen: RFC 0068.)
    clang::QualType type = expression->getType().getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    where.firm &= !CxxKinds::aliased(type->getAsCXXRecordDecl());
    if (llvm::isa<clang::CXXThisExpr>(expression)) {
      where.end += "this";
      return true;
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (variable == nullptr)
        return false;
      where.end += variable->getNameAsString() + "@" +
                   std::to_string(variable->getCanonicalDecl()->getID());
      where.read.push_back(variable);
      where.firm &=
          (variable->hasLocalStorage() ||
           variable->getType().isConstQualified()) &&
          (!changes.isLoose(variable) || !variable->getType()->isPointerType());
      return true;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression)) {
      const clang::Expr *base = member->getBase()->IgnoreParenImpCasts();
      if (!name(base, where))
        return false;
      // (Which object a pointer in memory is to may change unseen.)
      if (member->isArrow() &&
          !llvm::isa<clang::CXXThisExpr, clang::DeclRefExpr>(base))
        where.firm = false;
      where.end += "." + member->getMemberDecl()->getNameAsString();
      return true;
    }
    if (const auto *of = llvm::dyn_cast<clang::UnaryOperator>(expression);
        of != nullptr && of->getOpcode() == clang::UO_Deref) {
      if (!llvm::isa<clang::CXXThisExpr, clang::DeclRefExpr>(
              of->getSubExpr()->IgnoreParenImpCasts()))
        where.firm = false;
      return name(of->getSubExpr(), where);
    }
    // (`node->kids`, through an owner.)
    if (const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(expression);
        op != nullptr && op->getDirectCallee() != nullptr &&
        isLibrary(*op->getDirectCallee()) &&
        (op->getOperator() == clang::OO_Arrow ||
         (op->getOperator() == clang::OO_Star && op->getNumArgs() == 1))) {
      where.firm = false;
      return name(op->getArg(0), where);
    }
    return false;
  }

  [[nodiscard]] std::string said(clang::SourceRange range) const {
    return sourceText(clang::CharSourceRange::getTokenRange(range),
                      ast.getSourceManager(), ast.getLangOpts())
        .str();
  }

  [[nodiscard]] std::string text(const clang::Expr &expression) const {
    std::string shown = said(expression.getSourceRange());
    constexpr std::size_t Longest = 60;
    if (shown.size() > Longest || shown.find('\n') != std::string::npos)
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&expression)) {
        // (`std::ranges::find` is an object.)
        const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(call);
        const bool object =
            op != nullptr && op->getOperator() == clang::OO_Call;
        shown = said((object ? op->getArg(0) : call->getCallee())
                         ->getSourceRange()) +
                "(...)";
      }
    return shown;
  }

  /// Whether an object of `type` owns the elements that its iterators are at.
  static bool keepsElements(clang::QualType type) {
    type = type.getNonReferenceType();
    if (type->isPointerType())
      type = type->getPointeeType();
    const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    return record != nullptr &&
           (CxxKinds::tableIs(type, "values") ||
            table().classMember(CxxKinds::qualifiedName(*record), "resets",
                                "clear"));
  }

  /// `where` at `kind`, of the container `container`.
  Where of(const clang::Expr &container, Where::Kind kind,
           llvm::StringRef end) const {
    Where where;
    where.kind = kind;
    where.end = (end + ":").str();
    if (!name(&container, where))
      where.end.clear();
    where.inside = !where.end.empty();
    // A view may be assigned while an iterator of what it showed goes on.
    if (!keepsElements(container.getType())) {
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(container.IgnoreParenImpCasts());
      const auto *variable =
          named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                           : nullptr;
      where.firm &= variable != nullptr && variable->hasLocalStorage() &&
                    !variable->getType()->isReferenceType() &&
                    changes.stays(variable);
    }
    // (`m->find(key)` of a smart pointer calls its `operator->` first.)
    const auto *through = llvm::dyn_cast<clang::CXXOperatorCallExpr>(
        container.IgnoreParenImpCasts());
    if (through != nullptr && through->getOperator() == clang::OO_Arrow)
      where.shown = text(*through->getArg(0)) + "->";
    else
      where.shown =
          text(container) + (container.getType()->isPointerType() ? "->" : ".");
    where.shown += end;
    where.shown += "()";
    return where;
  }

  /// What the end that `expression` is names.
  Where endOf(const clang::Expr &expression, const State &state) const {
    Where where = valueOf(expression, state);
    if (where.kind == Where::Kind::End)
      return where;
    where = Where();
    where.kind = Where::Kind::End;
    where.end = "at:";
    if (const clang::VarDecl *last = localOf(&expression);
        last == nullptr || !name(strip(&expression), where))
      where.end.clear();
    where.shown = text(expression);
    return where;
  }

  /// What `call` gives, of an iterator.
  std::optional<Where> resultOf(const clang::CallExpr &call,
                                const State &state) const {
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call)) {
      const clang::CXXMethodDecl *method = member->getMethodDecl();
      if (method == nullptr || !method->getDeclName().isIdentifier() ||
          !isLibrary(*method) || member->getImplicitObjectArgument() == nullptr)
        return std::nullopt;
      const std::string record = CxxKinds::qualifiedName(*method->getParent());
      const std::string called = method->getNameAsString();
      const auto is = [&](llvm::StringRef clause) {
        return table().classMember(record, clause.str(), called);
      };
      const clang::Expr &object = *member->getImplicitObjectArgument();
      Where where;
      if (is("ends"))
        where = of(object, Where::Kind::End, "end");
      else if (is("starts"))
        where = of(object, Where::Kind::Unknown, "end");
      else if (is("rends"))
        where = of(object, Where::Kind::End, "rend");
      else if (is("rstarts"))
        where = of(object, Where::Kind::Unknown, "rend");
      else if (is("searches"))
        where = of(object, Where::Kind::Maybe, "end");
      else if (is("places") || (is("puts") && putsOne(*method)))
        where = of(object, Where::Kind::Element, "end");
      else
        return std::nullopt;
      // (`erase(key)` says how many.)
      if (!iterator(call.getType()) && where.kind != Where::Kind::Element)
        return std::nullopt;
      where.from = &call;
      return where;
    }
    const std::string called = functionOf(call);
    if (called.empty())
      return std::nullopt;
    const unsigned skipped =
        llvm::isa<clang::CXXOperatorCallExpr>(call) ? 1 : 0;
    if (call.getNumArgs() <= skipped)
      return std::nullopt;
    const clang::Expr &first = *call.getArg(skipped);
    if (table().functionIs(called, "ends"))
      return of(first, Where::Kind::End, "end");
    if (table().functionIs(called, "starts"))
      return of(first, Where::Kind::Unknown, "end");
    if (!table().functionIs(called, "searches") || !iterator(call.getType()))
      return std::nullopt;
    // The end is the second of the two iterators that give the range (after a
    // policy, if there is one), or the range's own.
    Where where;
    where.kind = Where::Kind::Maybe;
    const auto plain = [](clang::QualType type) {
      return type.getNonReferenceType().getCanonicalType().getUnqualifiedType();
    };
    bool found = false;
    for (unsigned i = skipped; i + 1 < call.getNumArgs() && !found; ++i)
      if (plain(call.getArg(i)->getType()) == plain(call.getType())) {
        const Where from = valueOf(*call.getArg(i), state);
        where = endOf(*call.getArg(i + 1), state);
        where.kind = Where::Kind::Maybe;
        where.firm &= from.firm;
        where.inside &= from.inside && from.end == where.end;
        found = true;
      }
    if (!found && skipped == 1)
      where = of(first, Where::Kind::Maybe, "end");
    where.from = &call;
    return where;
  }

  /// Whether `insert` puts one element there: none of a range, which may have
  /// none, or of a node handle, which may be empty.
  bool putsOne(const clang::CXXMethodDecl &method) const {
    const clang::QualType value = [&]() -> clang::QualType {
      for (const clang::NamedDecl *each :
           method.getParent()->lookup(&ast.Idents.get("value_type")))
        if (const auto *type = llvm::dyn_cast<clang::TypeDecl>(each))
          return ast.getTypeDeclType(type);
      return {};
    }();
    return !value.isNull() && method.getNumParams() <= 2 &&
           llvm::any_of(
               method.parameters(), [&](const clang::ParmVarDecl *parameter) {
                 return clang::ASTContext::hasSameUnqualifiedType(
                     parameter->getType().getNonReferenceType(), value);
               });
  }

  /// Where the iterator that `expression` is, is.
  Where valueOf(const clang::Expr &expression, const State &state) const {
    const clang::Expr *value = strip(&expression);
    if (const clang::VarDecl *variable = localOf(value)) {
      const auto found = state.find(variable);
      return found != state.end() ? found->second : Where();
    }
    // (`m.emplace(k, v).first`)
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(value);
        member != nullptr && iterator(member->getType())) {
      const Where made = valueOf(*member->getBase(), state);
      return made.kind == Where::Kind::Element &&
                     !iterator(member->getBase()->getType())
                 ? made
                 : Where();
    }
    if (const auto found = given.find(value); found != given.end())
      return found->second;
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(value);
        op != nullptr && op->getOpcode() == clang::BO_Assign)
      return valueOf(*op->getLHS(), state);
    if (const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(value);
        op != nullptr && op->getOperator() == clang::OO_Equal)
      return valueOf(*op->getArg(0), state);
    return {};
  }

  static void store(const clang::VarDecl &variable, Where where, State &state) {
    // What is named by the variable is not what it was.
    for (auto &[each, held] : state)
      if (llvm::is_contained(held.read, &variable))
        forget(held);
    if (where.kind == Where::Kind::Unknown && where.end.empty())
      state.erase(&variable);
    else
      state[&variable] = std::move(where);
  }

  /// Nothing names the container of `held` any more.
  static void forget(Where &held) {
    held.inside = false;
    if (held.kind != Where::Kind::Maybe)
      held.kind = Where::Kind::Unknown;
    held.end.clear();
    held.read.clear();
  }

  static bool join(State &into, const State &from) {
    bool changed = false;
    for (auto at = into.begin(); at != into.end();) {
      const auto other = from.find(at->first);
      Where &held = at->second;
      if (other == from.end()) {
        at = into.erase(at);
        changed = true;
        continue;
      }
      const Where &that = other->second;
      const Where before = held;
      if (held.end != that.end) {
        // (Nothing was asked on either way.)
        const bool both =
            held.kind == Where::Kind::Maybe && that.kind == Where::Kind::Maybe;
        forget(held);
        held.kind = both ? Where::Kind::Maybe : Where::Kind::Unknown;
      } else if (held.kind != that.kind) {
        const auto either = [&](Where::Kind kind) {
          return held.kind == kind || that.kind == kind;
        };
        if (either(Where::Kind::Maybe) && that.kind == Where::Kind::Maybe)
          held.from = that.from;
        held.kind = either(Where::Kind::Maybe) && either(Where::Kind::Element)
                        ? Where::Kind::Maybe
                        : Where::Kind::Unknown;
      }
      held.firm &= that.firm;
      held.inside &= that.inside;
      changed |= !(held == before);
      ++at;
    }
    return changed;
  }

  /// The operands of `asked`, a comparison for equality; `same`: `==`.
  struct Compared {
    const clang::Expr *left;
    const clang::Expr *right;
    bool same;
  };
  static std::optional<Compared> comparison(const clang::Expr &asked) {
    if (const auto *written =
            llvm::dyn_cast<clang::CXXRewrittenBinaryOperator>(&asked)) {
      const auto parts = written->getDecomposedForm();
      if (parts.Opcode != clang::BO_EQ && parts.Opcode != clang::BO_NE)
        return std::nullopt;
      return Compared{.left = parts.LHS,
                      .right = parts.RHS,
                      .same = parts.Opcode == clang::BO_EQ};
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(&asked);
        op != nullptr && op->isEqualityOp())
      return Compared{.left = op->getLHS(),
                      .right = op->getRHS(),
                      .same = op->getOpcode() == clang::BO_EQ};
    if (const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&asked);
        op != nullptr && op->getNumArgs() == 2 &&
        (op->getOperator() == clang::OO_EqualEqual ||
         op->getOperator() == clang::OO_ExclaimEqual))
      return Compared{.left = op->getArg(0),
                      .right = op->getArg(1),
                      .same = op->getOperator() == clang::OO_EqualEqual};
    return std::nullopt;
  }

  /// The local whose value `expression` is: itself, or as it was just assigned.
  const clang::VarDecl *assignedOf(const clang::Expr *expression) const {
    expression = strip(expression);
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(expression);
        op != nullptr && op->getOpcode() == clang::BO_Assign)
      expression = op->getLHS();
    else if (const auto *call =
                 llvm::dyn_cast<clang::CXXOperatorCallExpr>(expression);
             call != nullptr && call->getOperator() == clang::OO_Equal)
      expression = call->getArg(0);
    return localOf(expression);
  }

  /// What `asked` being `holds` says of the iterators it compares.
  void refine(const clang::Expr &asked, bool holds, State &state,
              bool now = true) const {
    const clang::Expr *condition = strip(&asked);
    if (const auto *no = llvm::dyn_cast<clang::UnaryOperator>(condition);
        no != nullptr && no->getOpcode() == clang::UO_LNot) {
      refine(*no->getSubExpr(), !holds, state, now);
      return;
    }
    if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(condition);
        both != nullptr && both->isLogicalOp()) {
      if (holds == (both->getOpcode() == clang::BO_LAnd)) {
        refine(*both->getLHS(), holds, state, now);
        refine(*both->getRHS(), holds, state, now);
      }
      return;
    }
    // `const bool found = it != m.end();`
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(condition)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (variable != nullptr && variable->hasLocalStorage() &&
          variable->getType()->isBooleanType() &&
          variable->getInit() != nullptr && changes.stays(variable) && now)
        refine(*variable->getInit(), holds, state, /*now=*/false);
      return;
    }
    if (const std::optional<Compared> parts = comparison(*condition))
      refineBy(*parts, *condition, holds, state, now);
  }

  void refineBy(const Compared &parts, const clang::Expr &condition, bool holds,
                State &state, bool now) const {
    for (const auto &[one, other] : {std::pair(parts.left, parts.right),
                                     std::pair(parts.right, parts.left)}) {
      const clang::VarDecl *variable = assignedOf(one);
      if (variable == nullptr || !iterator(variable->getType()) ||
          (!now && !changes.stays(variable)))
        continue;
      const auto found = state.find(variable);
      if (found == state.end())
        continue;
      Where &held = found->second;
      // (Its own end, named once more or by a local that holds it.)
      if (held.kind == Where::Kind::End && held.from == nullptr)
        continue;
      const Where end = endOf(*other, state);
      if (held.end.empty() || held.end != end.end) {
        held.kind = Where::Kind::Unknown;
        continue;
      }
      held.kind = holds == parts.same ? Where::Kind::End : Where::Kind::Element;
      if (held.kind == Where::Kind::End && held.from == nullptr)
        held.from = &condition;
      held.firm &= end.firm;
    }
  }

  void transfer(const clang::CFGBlock &block, State &state) {
    for (const clang::CFGElement &element : block)
      if (const auto statement = element.getAs<clang::CFGStmt>())
        visit(*statement->getStmt(), state);
  }

  /// Something was asked of each iterator that `asked` compares. What a branch
  /// makes of the answer `refine` says; a function that is given it may stop.
  void ask(const clang::Expr &asked, State &state) const {
    const std::optional<Compared> parts = comparison(asked);
    if (!parts)
      return;
    for (const clang::Expr *each : {parts->left, parts->right})
      if (const clang::VarDecl *variable = assignedOf(each))
        if (const auto found = state.find(variable);
            found != state.end() && found->second.kind == Where::Kind::Maybe)
          found->second.kind = Where::Kind::Unknown;
  }

  void visit(const clang::Stmt &statement, State &state) {
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(&statement))
      ask(*expression, state);
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement)) {
      for (const clang::Decl *each : declared->decls())
        declare(*each, state);
      return;
    }
    if (const auto *of = llvm::dyn_cast<clang::UnaryOperator>(&statement)) {
      if (of->getOpcode() == clang::UO_Deref)
        read(*of->getSubExpr(), of->getOperatorLoc(), nullptr, state);
      else if (of->isIncrementDecrementOp())
        step(*of, *of->getSubExpr(), of->isPostfix(), of->isIncrementOp(),
             state);
      return;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(&statement)) {
      if (member->isArrow() && member->getBase()->getType()->isPointerType())
        read(*member->getBase(), member->getOperatorLoc(), nullptr, state);
      return;
    }
    if (const auto *at =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(&statement)) {
      read(*at->getBase(), at->getExprLoc(), nullptr, state);
      return;
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(&statement)) {
      if (const clang::VarDecl *variable =
              op->isAssignmentOp() ? localOf(op->getLHS()) : nullptr) {
        Where where = op->getOpcode() == clang::BO_Assign
                          ? valueOf(*op->getRHS(), state)
                          : Where();
        store(*variable, std::move(where), state);
      }
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement))
      called(*call, state);
  }

  void declare(const clang::Decl &declaration, State &state) {
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(&declaration);
    if (variable == nullptr || variable->getInit() == nullptr ||
        !variable->hasLocalStorage() ||
        variable->getType()->isReferenceType() || changes.isLoose(variable))
      return;
    store(*variable, valueOf(*variable->getInit(), state), state);
  }

  /// `it++` and the like, on what `operand` names.
  void step(const clang::Expr &whole, const clang::Expr &operand, bool postfix,
            bool one, State &state) {
    const clang::VarDecl *variable = localOf(&operand);
    if (variable == nullptr)
      return;
    const auto found = state.find(variable);
    if (found == state.end())
      return;
    if (postfix)
      given[&whole] = found->second;
    Where stepped = found->second;
    // One step from an element goes to the next or to the end.
    stepped.inside &= one && stepped.kind == Where::Kind::Element;
    stepped.kind = Where::Kind::Unknown;
    stepped.from = nullptr;
    store(*variable, std::move(stepped), state);
  }

  /// Whether `call`, of a function that uses the elements of a range, is given
  /// all of a container, or what is left of it from an iterator.
  bool withinOne(const clang::CallExpr &call, const State &state) const {
    const unsigned skipped =
        llvm::isa<clang::CXXOperatorCallExpr>(call) ? 1 : 0;
    if (call.getNumArgs() <= skipped)
      return false;
    const clang::Expr &first = *call.getArg(skipped);
    if (!iterator(first.getType())) {
      const Where all = of(first, Where::Kind::End, "end");
      return keepsElements(first.getType()) &&
             !first.getType()->isPointerType() && all.firm && all.inside;
    }
    if (call.getNumArgs() <= skipped + 1)
      return false;
    const Where from = valueOf(first, state);
    const Where last = valueOf(*call.getArg(skipped + 1), state);
    return from.firm && from.inside && last.kind == Where::Kind::End &&
           last.firm && last.inside && from.end == last.end;
  }

  void called(const clang::CallExpr &call, State &state) {
    given.erase(&call);
    if (const std::string named = emit ? functionOf(call) : std::string();
        !named.empty() && table().functionIs(named, "walks"))
      atElement(function, call, withinOne(call, state));
    if (const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&call)) {
      switch (op->getOperator()) {
      case clang::OO_Star:
      case clang::OO_Arrow:
      case clang::OO_Subscript:
        if ((op->getOperator() == clang::OO_Star && op->getNumArgs() != 1) ||
            !iterator(op->getArg(0)->getType()))
          break;
        read(*op->getArg(0), op->getOperatorLoc(), op, state);
        return;
      case clang::OO_PlusPlus:
      case clang::OO_MinusMinus:
      case clang::OO_PlusEqual:
      case clang::OO_MinusEqual: {
        const bool known = atOne(valueOf(*op->getArg(0), state));
        step(*op, *op->getArg(0),
             op->getNumArgs() == 2 && !op->isAssignmentOp(),
             op->getOperator() == clang::OO_PlusPlus, state);
        if (op->getOperator() == clang::OO_PlusPlus && emit)
          atElement(function, *op, known);
        return;
      }
      case clang::OO_Equal:
        if (const clang::VarDecl *variable = localOf(op->getArg(0)))
          store(*variable, valueOf(*op->getArg(1), state), state);
        return;
      default:
        break;
      }
    }
    // What is given to `erase` is at an element.
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call)) {
      const clang::CXXMethodDecl *method = member->getMethodDecl();
      if (method != nullptr && method->getDeclName().isIdentifier() &&
          isLibrary(*method) && call.getNumArgs() == 1 &&
          table().classMember(CxxKinds::qualifiedName(*method->getParent()),
                              "removes", method->getNameAsString()) &&
          iterator(call.getArg(0)->getType()))
        read(*call.getArg(0), call.getArg(0)->getExprLoc(), nullptr, state,
             method);
    }
    // (What a function is given by reference it may set.)
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const unsigned skipped = objectArguments(call);
    for (unsigned i = skipped; i < call.getNumArgs(); ++i) {
      const clang::QualType type =
          callee != nullptr && i - skipped < callee->getNumParams()
              ? callee->getParamDecl(i - skipped)->getType()
              : clang::QualType();
      if (type.isNull() || (type->isLValueReferenceType() &&
                            !type->getPointeeType().isConstQualified()))
        if (const clang::VarDecl *variable = localOf(call.getArg(i)))
          store(*variable, Where(), state);
    }
    if (std::optional<Where> where = resultOf(call, state))
      given[&call] = std::move(*where);
  }

  /// Whether `where` is at an element, whatever the program does.
  static bool atOne(const Where &where) {
    return where.kind == Where::Kind::Element && where.firm && where.inside;
  }

  /// `iterator` is read through at `at`, by `through` if that is a call, or
  /// given to `eraser`.
  void read(const clang::Expr &value, clang::SourceLocation at,
            const clang::CXXOperatorCallExpr *through, State &state,
            const clang::CXXMethodDecl *eraser = nullptr) {
    if (!emit)
      return;
    const Where where = valueOf(value, state);
    if (through != nullptr && through->getOperator() != clang::OO_Subscript)
      atElement(function, *through, atOne(where));
    if (where.kind != Where::Kind::Maybe && where.kind != Where::Kind::End)
      return;
    const clang::VarDecl *variable = localOf(&value);
    const std::string shown = text(*strip(&value));
    const std::string end =
        where.shown.empty() ? std::string("the end") : quoted(where.shown);
    const std::string used =
        eraser != nullptr ? "is given to '" + eraser->getNameAsString() + "'"
                          : std::string("is read through");
    if (where.kind == Where::Kind::End)
      report(at, rule::IteratorEnd,
             quoted(shown) +
                 (shown == where.shown
                      ? std::string(" is at no element, and ")
                      : " is " + end + " here, which is at no element, and ") +
                 used,
             "read it where the comparison says that it is not the end");
    else
      report(at, rule::IteratorEnd,
             quoted(shown) + " may be " + end + ", and " + used +
                 " before it is compared with it",
             advice(where, variable, eraser));
    if (variable != nullptr)
      store(*variable, Where(), state);
  }

  static std::string quoted(const std::string &shown) {
    return "'" + shown + "'";
  }

  std::string advice(const Where &where, const clang::VarDecl *variable,
                     const clang::CXXMethodDecl *eraser) const {
    const std::string held =
        variable != nullptr ? variable->getNameAsString() : "it";
    std::string text = variable != nullptr
                           ? "ask first: "
                           : "keep it in a local and ask first: ";
    text += "'if (" + held +
            " == " + (where.shown.empty() ? std::string("end") : where.shown) +
            ")', and leave or stop the program there";
    // `m.find(key)`: what looks and reads in one, or takes the key.
    const auto *member =
        llvm::dyn_cast_or_null<clang::CXXMemberCallExpr>(where.from);
    const clang::CXXMethodDecl *method =
        member != nullptr ? member->getMethodDecl() : nullptr;
    if (method == nullptr || member->getNumArgs() != 1 ||
        iterator(member->getArg(0)->getType()))
      return text;
    const std::string object = said(member->getCallee()->getSourceRange());
    std::string key = said(member->getArg(0)->getSourceRange());
    // (A key of another type, `std::less<>`: neither takes one in C++20.)
    if (method->getPrimaryTemplate() != nullptr) {
      const auto *map = llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(
          method->getParent());
      const auto keys = map == nullptr ? llvm::SmallVector<clang::QualType, 4>()
                                       : CxxKinds::typeArguments(*map);
      const clang::CXXRecordDecl *made =
          keys.empty() ? nullptr : keys.front()->getAsCXXRecordDecl();
      if (made == nullptr || !isLibrary(*made))
        return text;
      key = shownType(keys.front(), ast) + "(" + key + ")";
    }
    const std::string base =
        object.substr(0, object.size() - method->getName().size());
    if (eraser != nullptr)
      text += "; or 'erase' the key itself, '" + base +
              eraser->getNameAsString() + "(" + key +
              ")', which removes nothing where there is none";
    else if (table().classMember(CxxKinds::qualifiedName(*method->getParent()),
                                 "keyed", method->getNameAsString()))
      text += "; or use '" + base + "at(" + key +
              ")', which stops the program where there is none";
    return text;
  }
};

/// The bodies of the lambdas in a function.
class Lambdas final : public clang::RecursiveASTVisitor<Lambdas> {
public:
  // NOLINTNEXTLINE(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitLambdaExpr(clang::LambdaExpr *lambda) {
    if (!lambda->isGenericLambda())
      found.push_back(lambda->getCallOperator());
    return true;
  }
  std::vector<const clang::CXXMethodDecl *> found;
};

/// Whether a body calls something that gives an iterator.
class Asks final : public clang::RecursiveASTVisitor<Asks> {
public:
  // NOLINTNEXTLINE(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitCallExpr(clang::CallExpr *call) {
    const auto *op = llvm::dyn_cast<clang::CXXOperatorCallExpr>(call);
    found |= op != nullptr && op->getDirectCallee() != nullptr &&
             isLibrary(*op->getDirectCallee()) &&
             (op->getOperator() == clang::OO_Star ||
              op->getOperator() == clang::OO_Arrow);
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(call))
      found |= member->getMethodDecl() != nullptr &&
               isLibrary(*member->getMethodDecl());
    else
      found |= call->getDirectCallee() != nullptr &&
               isLibrary(*call->getDirectCallee()) &&
               call->getType()->isPointerType();
    return !found;
  }
  bool found = false;
};

} // namespace

void checkIterators(
    clang::ASTContext &ast, const clang::FunctionDecl &function,
    const std::function<void(clang::SourceLocation, llvm::StringRef,
                             llvm::StringRef, llvm::StringRef)> &report,
    const ElementReport &atElement) {
  const clang::Stmt *body = function.getBody();
  if (body == nullptr || !ast.getLangOpts().CPlusPlus)
    return;
  // The visitors take what they walk as changeable; they change nothing.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
  auto *walked = const_cast<clang::Stmt *>(body);
  Asks asks;
  asks.TraverseStmt(walked);
  if (!asks.found)
    return;
  IteratorFlow(ast, function, *body, report, atElement).run();
  Lambdas lambdas;
  lambdas.TraverseStmt(walked);
  for (const clang::CXXMethodDecl *each : lambdas.found)
    if (each->getBody() != nullptr)
      IteratorFlow(ast, *each, *each->getBody(), report, atElement).run();
}

/// What a read at `call`, in the function that has the symbol before it, is
/// called: `:FILE:LINE:COLUMN:`, as its instructions' location says it.
static std::string placeOf(const clang::CallExpr &call,
                           const clang::ASTContext &ast) {
  const clang::PresumedLoc at =
      ast.getSourceManager().getPresumedLoc(call.getExprLoc());
  if (at.isInvalid())
    return {};
  return (":" + llvm::sys::path::filename(at.getFilename()) + ":" +
          llvm::Twine(at.getLine()) + ":" + llvm::Twine(at.getColumn()) + ":")
      .str();
}

struct NodeReads::Finder {
  NodeFinder nodes;
  OtherAllocators allocators;
  TypeLayouts layouts;
  clang::ASTNameGenerator names;
  /// The iterators' functions: whether each gives the value of a node.
  llvm::DenseMap<const clang::CXXMethodDecl *, bool> seen;
  /// The library's functions whose bodies were walked.
  llvm::DenseSet<const clang::FunctionDecl *> entered;
  /// The containers' functions that were asked about.
  llvm::DenseSet<const clang::FunctionDecl *> asked;
};

NodeReads::NodeReads(clang::ASTContext &ast, SafeUnit &unit)
    : unit(unit),
      finder(new Finder{
          .nodes = NodeFinder(ast),
          .allocators = OtherAllocators(ast),
          .layouts = TypeLayouts(ast, unit),
          .names = clang::ASTNameGenerator(ast),
          .seen = llvm::DenseMap<const clang::CXXMethodDecl *, bool>(),
          .entered = {},
          .asked = {}}) {}

NodeReads::~NodeReads() = default;

void NodeReads::read(const clang::FunctionDecl &within,
                     const clang::CallExpr &call, bool element) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const clang::ASTContext &ast = within.getASTContext();
  const std::string place = placeOf(call, ast);
  if (callee == nullptr || place.empty() || within.isDependentContext())
    return;
  const clang::QualType value = NodeFinder::named(callee->getReturnType());
  const bool known = element && !value->isIncompleteType() &&
                     !value->isDependentType() && !value->isFunctionType();
  llvm::StringSet<> inside;
  llvm::StringSet<> callees;
  symbolsOf(within, finder->names, inside);
  symbolsOf(*callee, finder->names, callees);
  for (const auto &one : inside)
    for (const auto &other : callees) {
      const std::string key = (one.getKey() + place + other.getKey()).str();
      if (callee->getOverloadedOperator() != clang::OO_Star &&
          callee->getOverloadedOperator() != clang::OO_Arrow) {
        unit.elementSteps.try_emplace(key, true).first->second &= element;
        continue;
      }
      const std::uint64_t bytes =
          known ? static_cast<std::uint64_t>(
                      ast.getTypeSizeInChars(value).getQuantity())
                : 0;
      const auto [found, first] = unit.elementReads.try_emplace(key, bytes);
      // (A macro makes several reads at one place.)
      if (!first && !known)
        found->second = 0;
    }
}

/// Whether a function of the library walks a range that it is given, or may
/// call one that does. A container's own functions know where its elements
/// are, but for the templates that take another's iterators.
static bool takesRanges(const clang::FunctionDecl &function) {
  const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
  return method == nullptr || method->isFunctionTemplateSpecialization() ||
         !core::LibrarySpec::shipped().classMember(
             CxxKinds::qualifiedName(*method->getParent()), "starts", "begin");
}

void NodeReads::add(
    const clang::FunctionDecl &function,
    llvm::function_ref<void(const clang::CXXConstructorDecl &)> made) {
  std::vector<const clang::FunctionDecl *> bodies{&function};
  while (!bodies.empty()) {
    const clang::FunctionDecl *body = bodies.back();
    bodies.pop_back();
    bool reads = false;
    Reads([&](const clang::CXXMethodDecl &callee) { reads |= node(callee); },
          [&](const clang::FunctionDecl &callee) {
            if (const auto *constructor =
                    llvm::dyn_cast<clang::CXXConstructorDecl>(&callee);
                constructor != nullptr && body != &function)
              made(*constructor);
            if (body == &function)
              asks(callee);
            const clang::FunctionDecl *defined = callee.getDefinition();
            if (defined != nullptr && takesRanges(*defined) &&
                finder->entered.insert(defined).second)
              bodies.push_back(defined);
            // The visitor takes what it walks as changeable; it changes
            // nothing.
          })
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        .TraverseDecl(const_cast<clang::FunctionDecl *>(body));
    if (reads && body != &function)
      symbolsOf(*body, finder->names, unit.nodeReaders);
  }
}

/// The members of `record` that are no records, and where each is.
static void
scalarsOf(const clang::CXXRecordDecl &record, std::uint64_t at,
          std::vector<std::pair<std::uint64_t, clang::QualType>> &out) {
  const clang::CXXRecordDecl *definition = record.getDefinition();
  constexpr std::size_t Most = 8;
  if (definition == nullptr || definition->isInvalidDecl() ||
      definition->isDependentType() || definition->getNumVBases() != 0 ||
      out.size() >= Most)
    return;
  const clang::ASTContext &ast = record.getASTContext();
  const clang::ASTRecordLayout &layout = ast.getASTRecordLayout(definition);
  for (const clang::CXXBaseSpecifier &base : definition->bases())
    if (const clang::CXXRecordDecl *of = base.getType()->getAsCXXRecordDecl())
      scalarsOf(*of,
                at + static_cast<std::uint64_t>(
                         layout.getBaseClassOffset(of).getQuantity()),
                out);
  for (const clang::FieldDecl *field : definition->fields()) {
    const std::uint64_t offset =
        at +
        (layout.getFieldOffset(field->getFieldIndex()) / ast.getCharWidth());
    if (const clang::CXXRecordDecl *of = field->getType()->getAsCXXRecordDecl())
      scalarsOf(*of, offset, out);
    else
      out.emplace_back(offset, field->getType().getCanonicalType());
  }
}

void NodeReads::asks(const clang::FunctionDecl &callee) {
  const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
  if (method == nullptr || method->isStatic() ||
      !finder->asked.insert(method).second)
    return;
  const clang::CXXRecordDecl &record = *method->getParent();
  const std::string name = CxxKinds::qualifiedName(record);
  const core::LibrarySpec &table = core::LibrarySpec::shipped();
  const bool indexed = method->getOverloadedOperator() == clang::OO_Subscript &&
                       method->getNumParams() == 1 &&
                       table.classIs(name, "indexes");
  if (!indexed &&
      (!method->getDeclName().isIdentifier() ||
       !table.classMember(name, "nonempty", method->getNameAsString())))
    return;
  // What the object is made of says which library's it is, and so how to ask.
  std::vector<std::pair<std::uint64_t, clang::QualType>> scalars;
  scalarsOf(record, 0, scalars);
  const auto pointer = [&](std::size_t index, std::uint64_t at) {
    return scalars.size() > index && scalars[index].first == at &&
           scalars[index].second->isPointerType();
  };
  const auto bit = [&](std::size_t index, std::uint64_t at) {
    return scalars.size() > index && scalars[index].first == at &&
           scalars[index].second->isSpecificBuiltinType(
               clang::BuiltinType::UInt);
  };
  constexpr std::uint64_t Word = sizeof(std::uint64_t);
  const bool bits =
      pointer(0, 0) && bit(1, Word) && pointer(2, 2 * Word) && bit(3, 3 * Word);
  // (libc++'s `std::vector<bool>`: the words, and the number of bits.)
  const auto number = [&](std::size_t index, std::uint64_t at) {
    return scalars.size() > index && scalars[index].first == at &&
           scalars[index].second->isSpecificBuiltinType(
               clang::BuiltinType::ULong);
  };
  const bool counted = pointer(0, 0) && number(1, Word) && number(2, 2 * Word);
  // (libc++'s `std::valarray`, whose elements it compared with nothing before
  // its version 20.)
  const bool range = indexed && scalars.size() == 2 && pointer(0, 0) &&
                     pointer(1, Word) &&
                     scalars[0].second == scalars[1].second &&
                     !scalars[0].second->getPointeeType()->isIncompleteType() &&
                     method->getParamDecl(0)->getType()->isIntegerType();
  const bool ring = !indexed && pointer(0, 0) && pointer(1, Word) &&
                    scalars[0].second == scalars[1].second &&
                    scalars[0].second->getPointeeType()->isRecordType() &&
                    name != "std::vector";
  if (!bits && !ring && !counted && !range)
    return;
  using Shape = SafeUnit::ElementAsk::Shape;
  Shape shape = Shape::Ring;
  if (bits)
    shape = Shape::Bits;
  else if (counted)
    shape = Shape::CountedBits;
  else if (range)
    shape = Shape::Range;
  llvm::StringSet<> symbols;
  symbolsOf(*method, finder->names, symbols);
  const std::string shown = bits || counted ? name + "<bool>" : name;
  const std::uint64_t element =
      range ? static_cast<std::uint64_t>(
                  record.getASTContext()
                      .getTypeSizeInChars(scalars[0].second->getPointeeType())
                      .getQuantity())
            : 0;
  for (const auto &symbol : symbols)
    unit.elementAsks[symbol.getKey()] = {
        .shape = shape,
        .indexed = indexed,
        .element = element,
        .message =
            indexed
                ? "the index is not less than the size of the '" + shown + "'"
                : "'" + method->getNameAsString() +
                      "' needs an element, and the '" + shown + "' has none"};
}

bool NodeReads::node(const clang::CXXMethodDecl &callee) {
  const auto [found, first] =
      finder->seen.try_emplace(callee.getCanonicalDecl(), false);
  if (!first)
    return found->second;
  const auto node = finder->nodes.nodeOf(callee);
  if (!node)
    return false;
  const std::string layout = finder->layouts.layoutOf(node->type);
  if (layout.empty())
    return false;
  const clang::ASTContext &ast = callee.getASTContext();
  llvm::StringSet<> symbols;
  symbolsOf(callee, finder->names, symbols);
  for (const auto &symbol : symbols)
    unit.nodeReads[symbol.getKey()] = {
        .layout = layout,
        .offset = node->offset,
        .bytes = node->bytes,
        .elsewhere = finder->allocators.gives(
            ast.getCanonicalTagType(callee.getParent()))};
  return found->second = true;
}

} // namespace weavec::frontend

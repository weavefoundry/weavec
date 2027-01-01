//===- Definitions.cpp - Safe units agree when they are linked ------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0051 §5. A unit's record is a table the comparison reads and a string
// area it reads only to report a mismatch, so that a link touches little of
// each object:
//
//   "weavec-defs 4\n"  u32 count  u32 string bytes  u32 flags
//   count entries of 40 bytes, little-endian:
//     u8 kind, 3 bytes of zero, u32 name, u64 key, u64 hash, u32 place,
//     u32 description, u32 users, 4 bytes of zero
//   the strings, each ending in a zero byte (the u32s are their offsets)
//
// Flag 1 says the unit is a safe unit; a unit of guarded code alone has a
// record too (RFC 0057 §7.2), which marks its object as code WeaveC
// compiled. The kinds:
//
//   T  a C++ class, struct, union or enumeration other units can name (its
//      qualified name): Clang's ODR hash of its definition, its layout (size,
//      alignment, each base's and field's offset) and the WeaveC annotations
//      of the class and its members
//   F  a function with external linkage the unit defines or names (its
//      symbol): its result's and parameters' types, `noreturn`, and the
//      annotations of its parameters and result
//   G  a global with external linkage the unit defines or names: its type
//      (with its array bound), its alignment, and its annotations
//   C  a C struct, union or enumeration that a recorded function or global
//      names in its type, with those declarations (`users`, comma-separated):
//      C has no one-definition rule, so two units' differ only where they
//      share a user
//   X  RFC 0057 §7.1: a function or global safe code uses that the unit
//      does not define, that has no row and no contract, and through which
//      a pointer crosses (its symbol, without Mach-O's `_`): the first
//      place, the contract the planner proposes (the description), and in
//      `users`, separated by tabs, the use (`call`, `address`, `global`),
//      the function it is in, the number of places and the source's name.
//      The link finds its definition in an input that carries a record, or
//      reports `foreign-call`
//   K  a function the unit calls by a contract or a row of the table
//      (hash 1 for a declared contract), N one through which nothing
//      crosses, U one that code that is not safe calls with no contract:
//      what the link's summary counts
//   S  RFC 0067 §7: a function that a thread runs: where one is started, and
//      in `users`, separated by tabs, the functions it reaches that this unit
//      does not define, or (`*` and a type) calls through a pointer
//   R  the same of a function that other units can call, or whose address is
//      taken (by its type)
//   H  a use of a global that is not safe to share, by one of those: its name,
//      the use's place, and what is wrong with it (the description); in
//      `users`, the global, if it is only read and that is wrong only where
//      some unit has a V of it
//   V  a global that other units can name, which the unit may change while a
//      thread runs, unseen: the place, and how (the description)
//
//   O  RFC 0068, amendment 14: a C++ class that the unit only declares, as
//      WEAVEC_ALIASED: the place. The T of its definition says `aliased` in
//      `users`
//
// `key` is a hash of the kind and the name, `hash` of what the units must
// agree on. Records follow one another with nothing between them (an ELF
// partial link, `ld -r`, joins its objects'). The record is in a section
// the linker does not copy into the image it links (Mach-O's debug
// attribute, ELF's SHF_EXCLUDE): an image carries none of its units'
// records, nor does a Mach-O partial link. An LTO object's record is its
// bitcode's `__weavec.defs`.
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Definitions.h"

#include "GuardPassImpl.h"
#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Mangle.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/CharInfo.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Basic/TargetInfo.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/BinaryFormat/Magic.h"
#include "llvm/Demangle/Demangle.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/Object/Archive.h"
#include "llvm/Object/Binary.h"
#include "llvm/Object/IRObjectFile.h"
#include "llvm/Object/ObjectFile.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/Parallel.h"
#include "llvm/Support/xxhash.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

#include <array>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace weavec::frontend {

//===----------------------------------------------------------------------===//
// The record (§5.1)
//===----------------------------------------------------------------------===//

/// The header's flags: the unit is a safe unit; the object holds code
/// WeaveC did not compile too (a partial link's: RFC 0057, amendment).
static constexpr std::uint32_t DefinitionsSafeUnit = 1;
static constexpr std::uint32_t DefinitionsMixed = 2;

std::string mixedRecord() {
  std::string record = DefinitionsHeader.str();
  const auto put = [&record](std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
      record.push_back(static_cast<char>((value >> (8 * i)) & 0xFFU));
  };
  put(0);
  put(1);
  put(DefinitionsMixed);
  record.push_back('\0');
  return record;
}

/// The WeaveC annotations of a type, as text; the parameters of a function by
/// what `names` calls them.
static std::string
annotationText(clang::QualType type, const clang::ASTContext &ast,
               const llvm::StringMap<std::string> &names = {}) {
  // (`WEAVEC_OWNED WEAVEC_ESCAPES`, in either order.)
  std::set<std::string> each;
  for (const TypeAnnotation &annotation : annotationsOf(type, ast))
    each.insert((annotation.name + "(" +
                 renamed(annotation.argument, names).value_or("") + ")")
                    .str());
  return llvm::join(each, "");
}

/// Objects of the class are referred to (WEAVEC_ALIASED, RFC 0068), by what it
/// says or one of its bases does.
// NOLINTNEXTLINE(misc-no-recursion)
static bool isAliased(const clang::CXXRecordDecl *record) {
  return record != nullptr &&
         (hasAnnotateAttr(*record->getMostRecentDecl(), AliasedAnnotation) ||
          (record->hasDefinition() &&
           llvm::any_of(
               record->bases(), [](const clang::CXXBaseSpecifier &base) {
                 return isAliased(base.getType()->getAsCXXRecordDecl());
               })));
}

/// The WeaveC annotations a declaration carries as attributes, but those
/// that say whether its own code is safe (a declaration and its definition
/// may differ in them).
static std::string attributeText(const clang::Decl &declaration) {
  std::string text;
  for (const auto *annotate :
       declaration.specific_attrs<clang::AnnotateAttr>()) {
    const llvm::StringRef name = annotate->getAnnotation();
    // What the source writes, not what a unit's checker adds (a fast unit's
    // field annotations, placed locals).
    if (annotate->isImplicit() || !name.starts_with("weavec.") ||
        name == SafeAnnotation || name == GuardedAnnotation ||
        name == "weavec.unsafe" || name.starts_with(PlacedAnnotation) ||
        name == FieldAnnotation || name == CountAnnotation)
      continue;
    text += name.str() + ";";
  }
  return text;
}

namespace {

struct Entry {
  char kind = 'T';
  std::string name;
  std::uint64_t hash = 0;
  std::string place;
  std::string description;
  std::set<std::string> users;
  /// `X`: the users' text as it is.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string usersText = {};
};

class Recorder final : public clang::RecursiveASTVisitor<Recorder> {
public:
  Recorder(clang::ASTContext &ast, const SafeUnit &unit)
      : ast(ast), sources(ast.getSourceManager()), names(ast),
        policy(ast.getPrintingPolicy()), unfit(unit.unfitParts) {
    policy.SuppressTagKeyword = false;
    // (C spells it `_Bool`, or `bool` where <stdbool.h> is included and
    // Clang had a diagnostic to print.)
    policy.Bool = true;
    // (Amendment 28: a header that C and C++ files include says one thing:
    // `double (*)(void)`, `restrict`.)
    policy.UseVoidForZeroParams = false;
    policy.Restrict = true;
    // (A unit may name a header by another path.)
    policy.AnonymousTagNameStyle =
        llvm::to_underlying(clang::PrintingPolicy::AnonymousTagMode::Plain);
  }

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
    return false;
  }

  bool TraverseDecl(clang::Decl *declaration) {
    if (declaration != nullptr &&
        !llvm::isa<clang::TranslationUnitDecl>(declaration) &&
        sources.isInSystemHeader(declaration->getLocation()))
      return true;
    // A function's own declarations (its locals, local classes) are its
    // own.
    if (auto *function =
            llvm::dyn_cast_or_null<clang::FunctionDecl>(declaration)) {
      WalkUpFromFunctionDecl(function);
      return true;
    }
    return clang::RecursiveASTVisitor<Recorder>::TraverseDecl(declaration);
  }

  bool VisitTagDecl(clang::TagDecl *tag) {
    if (const auto *named = llvm::dyn_cast<clang::CXXRecordDecl>(tag);
        named != nullptr && !named->hasDefinition() &&
        named->isExternallyVisible() && !named->isDependentContext() &&
        named->getIdentifier() != nullptr &&
        named->getDescribedClassTemplate() == nullptr &&
        !llvm::isa<clang::ClassTemplateSpecializationDecl>(named) &&
        isAliased(named)) {
      std::string name = named->getQualifiedNameAsString();
      if (seen.insert("O" + name).second)
        add({.kind = 'O',
             .name = std::move(name),
             .hash = 0,
             .place = placeOf(named->getLocation()),
             .description = {},
             .users = {}});
      return true;
    }
    if (!tag->isThisDeclarationADefinition() || tag->isInvalidDecl() ||
        tag->isDependentContext() || tag->getIdentifier() == nullptr ||
        llvm::isa<clang::ClassTemplateSpecializationDecl>(tag))
      return true;
    if (const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(tag);
        record != nullptr &&
        (record->isLambda() || record->getDescribedClassTemplate() != nullptr))
      return true;
    if (ast.getLangOpts().CPlusPlus) {
      if (!tag->isExternallyVisible())
        return true;
      add(entryOf(*tag, 'T'));
    } else {
      tags[tagName(*tag)] = tag;
    }
    return true;
  }

  bool VisitFunctionDecl(clang::FunctionDecl *function) {
    if (function->isImplicit() || function->isDeleted() ||
        function->isDefaulted() || function->isDependentContext() ||
        !function->isExternallyVisible() ||
        function->getTemplatedKind() != clang::FunctionDecl::TK_NonTemplate ||
        llvm::isa<clang::CXXDeductionGuideDecl>(function))
      return true;
    const clang::FunctionDecl *chosen = function->getDefinition();
    if (chosen == nullptr) {
      if (!function->isReferenced())
        return true;
      chosen = function->getFirstDecl();
      // RFC 0057 §3: a contract is the declaration units agree on.
      for (const clang::FunctionDecl *each : function->redecls())
        if (!attributeText(*each).empty() &&
            llvm::any_of(each->specific_attrs<clang::AnnotateAttr>(),
                         [](const clang::AnnotateAttr *annotate) {
                           return annotate->getAnnotation() ==
                                  ForeignAnnotation;
                         }))
          chosen = each;
    }
    const std::string symbol = symbolOf(*chosen);
    if (symbol.empty() || !seen.insert("F" + symbol).second)
      return true;
    Entry entry{.kind = 'F',
                .name = symbol,
                .hash = llvm::xxh3_64bits(signature(*chosen)),
                .place = placeOf(chosen->getLocation()),
                .description = describe(*chosen),
                .users = {}};
    if (!ast.getLangOpts().CPlusPlus) {
      usersOf(chosen->getReturnType(), symbol);
      for (const clang::ParmVarDecl *parameter : chosen->parameters())
        usersOf(parameter->getType(), symbol);
    }
    add(std::move(entry));
    return true;
  }

  bool VisitVarDecl(clang::VarDecl *variable) {
    if (llvm::isa<clang::ParmVarDecl>(variable) ||
        !(variable->isFileVarDecl() || variable->isStaticDataMember()) ||
        variable->getDeclContext()->isDependentContext() ||
        !variable->isExternallyVisible() ||
        variable->getDescribedVarTemplate() != nullptr ||
        llvm::isa<clang::VarTemplateSpecializationDecl>(variable) ||
        variable->getType()->isIncompleteArrayType())
      return true;
    const clang::VarDecl *chosen = variable->getDefinition();
    if (chosen == nullptr) {
      if (!variable->isReferenced())
        return true;
      chosen = variable->getFirstDecl();
    }
    const std::string symbol = symbolOf(*chosen);
    if (symbol.empty() || !seen.insert("G" + symbol).second)
      return true;
    const clang::QualType type = chosen->getType();
    std::string text = canonical(type);
    if (chosen->getTLSKind() != clang::VarDecl::TLS_None)
      text += " thread_local";
    // (J.2 item 70: an alignment specifier is part of what units agree on.)
    if (chosen->hasAttr<clang::AlignedAttr>())
      text += " aligned(" +
              llvm::utostr(static_cast<std::uint64_t>(
                  ast.getDeclAlign(chosen).getQuantity())) +
              ")";
    text += annotationText(type, ast) + attributeText(*chosen);
    if (!ast.getLangOpts().CPlusPlus)
      usersOf(type, symbol);
    add({.kind = 'G',
         .name = symbol,
         .hash = llvm::xxh3_64bits(text),
         .place = placeOf(chosen->getLocation()),
         .description = written(type),
         .users = {}});
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  /// RFC 0057 §7.1: what the unit calls that it does not define.
  void foreign(const SafeUnit &unit) {
    for (const ForeignUse &use : unit.expects) {
      // (Under the survey nothing is an error yet: the ledger lists it.)
      if (use.surveyed || use.symbol.empty())
        continue;
      add({.kind = 'X',
           .name = use.symbol,
           .hash = 0,
           .place = use.file + ":" + std::to_string(use.line) + ":" +
                    std::to_string(use.column),
           .description = use.proposal,
           .users = {},
           .usersText = use.use + "\t" + use.caller + "\t" +
                        std::to_string(use.places) + "\t" + use.function});
    }
    const auto listed = [&](char kind, const std::string &name,
                            std::uint64_t hash) {
      if (!name.empty() && seen.insert(std::string(1, kind) + name).second)
        add({.kind = kind,
             .name = name,
             .hash = hash,
             .place = {},
             .description = {},
             .users = {}});
    };
    for (const ForeignFunction &each : unit.foreign)
      if (each.safeCalls + each.guardedCalls != 0)
        listed('K', each.function, each.contract == "declared" ? 1 : 0);
    for (const ForeignUse &use : unit.uncrossed)
      listed('N', use.symbol, 0);
    for (const ForeignUse &use : unit.unchecked)
      listed('U', use.symbol, 0);
    for (const SafeUnit::ThreadReach &each : unit.threadReach) {
      add({.kind = each.started ? 'S' : 'R',
           .name = each.name,
           .hash = 0,
           .place = each.place,
           .description = {},
           .users = {},
           .usersText = llvm::join(each.calls, "\t")});
      for (const SafeUnit::ThreadReach::Use &use : each.uses)
        add({.kind = 'H',
             // (Two files may each have a `worker`.)
             .name = each.started ? each.name + "@" + each.place : each.name,
             .hash = 0,
             .place = use.place,
             .description = use.message,
             .users = {},
             .usersText = use.global});
      std::vector<std::string> types;
      std::vector<std::string> places;
      for (const SafeUnit::ThreadReach::Use &use : each.changes) {
        types.push_back(use.global);
        places.push_back(use.place + "\n" + use.message);
      }
      if (!types.empty())
        add({.kind = 'I',
             .name = each.started ? each.name + "@" + each.place : each.name,
             .hash = 0,
             .place = {},
             .description = llvm::join(places, "\t"),
             .users = {},
             .usersText = llvm::join(types, "\t")});
    }
    for (const auto &[kind, members] :
         {std::pair('W', &unit.memberChanges),
          std::pair('M', &unit.memberReads),
          std::pair('L', &unit.sharedStructs),
          std::pair('A', &unit.assumedStructs),
          std::pair('B', &unit.unsharedStructs),
          std::pair('D', &unit.erasedGiven), std::pair('E', &unit.erasedMoves),
          std::pair('Y', &unit.threadReads), std::pair('J', &unit.erasedTaken),
          std::pair('P', &unit.reliedClasses),
          std::pair('Q', &unit.unfitClasses)})
      for (const SafeUnit::ThreadMember &each : *members)
        add({.kind = kind,
             .name = each.key,
             .hash = 0,
             .place = each.place,
             .description = each.message,
             .users = {},
             .usersText = each.subject});
    for (const SafeUnit::ThreadReach::Use &kept : unit.threadKept)
      add({.kind = 'V',
           .name = kept.global,
           .hash = 0,
           .place = kept.place,
           .description = kept.message,
           .users = {}});
  }

  /// The record: its header, then the entries, and (C) the tags the
  /// recorded declarations name.
  std::string text(std::uint32_t flags) {
    for (const auto &[tag, users] : tagUsers) {
      const auto found = tags.find(tag);
      if (found == tags.end())
        continue;
      Entry entry = entryOf(*found->second, 'C');
      entry.users = users;
      add(std::move(entry));
    }
    std::string strings;
    llvm::StringMap<std::uint32_t> offsets;
    const auto string = [&](llvm::StringRef text) {
      const auto [found, added] =
          offsets.try_emplace(text, static_cast<std::uint32_t>(strings.size()));
      if (added) {
        strings += text;
        strings.push_back('\0');
      }
      return found->second;
    };
    std::string table;
    const auto put = [](std::string &into, std::uint64_t value,
                        unsigned bytes) {
      for (unsigned i = 0; i < bytes; ++i)
        into.push_back(static_cast<char>((value >> (8 * i)) & 0xFFU));
    };
    for (const Entry &entry : entries) {
      std::string users = entry.usersText;
      for (const std::string &user : entry.users) {
        if (!users.empty())
          users += ',';
        users += user;
      }
      table.push_back(entry.kind);
      table.append(3, '\0');
      put(table, string(entry.name), 4);
      put(table, llvm::xxh3_64bits(std::string(1, entry.kind) + entry.name), 8);
      put(table, entry.hash, 8);
      put(table, string(entry.place), 4);
      put(table, string(entry.description), 4);
      put(table, string(users), 4);
      put(table, 0, 4);
    }
    // (A record's strings are never empty: the reader tells a whole record
    // by their last byte.)
    if (strings.empty())
      strings.push_back('\0');
    std::string out = DefinitionsHeader.str();
    put(out, entries.size(), 4);
    put(out, strings.size(), 4);
    put(out, flags, 4);
    return out + table + strings;
  }

private:
  clang::ASTContext &ast;
  const clang::SourceManager &sources;
  clang::ASTNameGenerator names;
  clang::PrintingPolicy policy;
  /// What `SafeUnit::unfitParts` says.
  const std::map<std::string, std::string> &unfit;
  std::vector<Entry> entries;
  std::set<std::string> seen;
  /// C: the tags the unit defines, and which recorded declarations name
  /// each.
  std::map<std::string, const clang::TagDecl *> tags;
  std::map<std::string, std::set<std::string>> tagUsers;

  void add(Entry entry) { entries.push_back(std::move(entry)); }

  std::string placeOf(clang::SourceLocation at) const {
    const clang::PresumedLoc presumed = sources.getPresumedLoc(at);
    if (presumed.isInvalid())
      return "<unknown>";
    return (llvm::Twine(presumed.getFilename()) + ":" +
            llvm::Twine(presumed.getLine()) + ":" +
            llvm::Twine(presumed.getColumn()))
        .str();
  }

  std::string symbolOf(const clang::NamedDecl &declaration) {
    std::string symbol = names.getName(&declaration);
    llvm::StringRef name = symbol;
    name.consume_front(ast.getTargetInfo().getUserLabelPrefix());
    return name.str();
  }

  /// `struct node`, `union value`, `enum color`.
  static std::string tagName(const clang::TagDecl &tag) {
    return (tag.getKindName() + " " + tag.getName()).str();
  }

  /// The tags a C declaration of `user` names, through pointers, arrays,
  /// functions and typedefs.
  void usersOf(clang::QualType type, const std::string &user) {
    for (unsigned depth = 0; depth < 8 && !type.isNull(); ++depth) {
      type = type.getCanonicalType();
      if (const auto *tag = type->getAsTagDecl()) {
        if (tag->getIdentifier() != nullptr)
          tagUsers[tagName(*tag)].insert(user);
        return;
      }
      if (type->isPointerType())
        type = type->getPointeeType();
      else if (type->isArrayType())
        type =
            llvm::cast<clang::ArrayType>(type.getTypePtr())->getElementType();
      else
        return;
    }
  }

  /// The type itself, as every unit writes it: `wchar_t` and its like, types
  /// of their own in C++, are integers in C.
  std::string canonical(clang::QualType type) const {
    std::string text = type.getCanonicalType().getAsString(policy);
    if (!ast.getLangOpts().CPlusPlus)
      return text;
    const clang::TargetInfo &target = ast.getTargetInfo();
    const std::array<std::pair<llvm::StringRef, clang::TargetInfo::IntType>, 4>
        characters{{{"wchar_t", target.getWCharType()},
                    {"char8_t", clang::TargetInfo::UnsignedChar},
                    {"char16_t", target.getChar16Type()},
                    {"char32_t", target.getChar32Type()}}};
    const auto inName = [&](std::size_t at) {
      return at < text.size() && clang::isAsciiIdentifierContinue(
                                     static_cast<unsigned char>(text[at]));
    };
    for (const auto &[name, integer] : characters)
      for (std::size_t at = text.find(name); at != std::string::npos;
           at = text.find(name, at + 1))
        if ((at == 0 || !inName(at - 1)) && !inName(at + name.size()))
          text.replace(at, name.size(),
                       clang::TargetInfo::getTypeName(integer));
    return text;
  }

  /// What the units that call a function agree on.
  std::string signature(const clang::FunctionDecl &function) const {
    // The result and the parameters, not the whole type: a defaulted or
    // implicit member's exception specification is computed when a unit
    // needs it, so units differ in it for one declaration.
    std::string text = canonical(function.getReturnType()) + "(";
    // Each parameter's type as the function's type has it: a top-level
    // `const` on a definition's parameter is the definition's own.
    for (const clang::ParmVarDecl *parameter : function.parameters())
      text +=
          canonical(
              parameter->getType().getCanonicalType().getUnqualifiedType()) +
          ',';
    text += function.isVariadic() ? "...)" : ")";
    if (saysNoReturn(function))
      text += " noreturn";
    // (`size` in the header and `count` in the definition are one bound.)
    llvm::StringMap<std::string> places;
    for (const clang::ParmVarDecl *parameter : function.parameters())
      if (!parameter->getName().empty())
        places[parameter->getName()] =
            "$" + llvm::utostr(parameter->getFunctionScopeIndex());
    text += annotationText(function.getReturnType(), ast, places);
    text += attributeText(function);
    for (const clang::ParmVarDecl *parameter : function.parameters())
      text += "|" + annotationText(parameter->getType(), ast, places) +
              attributeText(*parameter) +
              // (A caller that does not see it takes the result to point
              // elsewhere, and keeps a local it gave in its own frame.)
              (parameter->hasAttr<clang::LifetimeBoundAttr>() ? "lifetimebound"
                                                              : "");
    return text;
  }

  /// A record's members, bases and member functions, as text. (Not Clang's
  /// ODR hash: it covers the bodies, which §5.1 does not compare, and that
  /// of a member function that uses `->` on a smart pointer depends on what
  /// the unit used `->` on before.)
  std::string shape(const clang::RecordDecl &record) const {
    std::string text = record.getKindName().str() + attributeText(record);
    const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(&record);
    const clang::ASTRecordLayout &layout = ast.getASTRecordLayout(&record);
    text +=
        ";" + number(layout.getSize()) + "/" + number(layout.getAlignment());
    if (cxx != nullptr) {
      for (const clang::CXXBaseSpecifier &base : cxx->bases()) {
        text += ";base " + canonical(base.getType());
        if (base.isVirtual())
          text += " virtual";
        else if (const clang::CXXRecordDecl *of =
                     base.getType()->getAsCXXRecordDecl())
          text += "@" + number(layout.getBaseClassOffset(of));
      }
      // (What is implicit is declared when a unit needs it.)
      for (const clang::CXXMethodDecl *method : cxx->methods())
        if (!method->isImplicit()) {
          text += ";" + method->getDeclName().getAsString() + " " +
                  method->getMethodQualifiers().getAsString() + " " +
                  signature(*method);
          text += method->isVirtual() ? " virtual" : "";
          text += method->isPureVirtual() ? " pure" : "";
          text += method->isDeleted() ? " deleted" : "";
          text += method->isStatic() ? " static" : "";
        }
    }
    for (const clang::FieldDecl *member : record.fields()) {
      const clang::QualType type = member->getType();
      text += ";" + member->getName().str() + "@" +
              llvm::utostr(layout.getFieldOffset(member->getFieldIndex())) +
              annotationText(type, ast) + attributeText(*member);
      text += member->isMutable() ? " mutable " : " ";
      if (member->isBitField())
        text += llvm::utostr(member->getBitWidthValue()) + " bits ";
      // A type with no name is described in place.
      const auto *tag = type->getAsRecordDecl();
      const bool unnamed = tag != nullptr && tag->getIdentifier() == nullptr &&
                           tag->getTypedefNameForAnonDecl() == nullptr &&
                           !type->isPointerType();
      text += unnamed ? "{" + shape(*tag) + "}" : canonical(type);
    }
    return text;
  }
  static std::string number(clang::CharUnits units) {
    return llvm::itostr(units.getQuantity());
  }

  /// A type's entry: its shape, layout and annotations.
  Entry entryOf(const clang::TagDecl &tag, char kind) {
    std::string text;
    std::string description;
    if (const auto *record = llvm::dyn_cast<clang::RecordDecl>(&tag)) {
      text = shape(*record);
      description =
          number(ast.getASTRecordLayout(record).getSize()) + " bytes:";
      bool first = true;
      for (const clang::FieldDecl *member : record->fields()) {
        description += (first ? " '" : ", '") +
                       member->getType().getAsString(policy) + " " +
                       member->getName().str() + "'";
        first = false;
      }
    } else if (const auto *enumeration =
                   llvm::dyn_cast<clang::EnumDecl>(&tag)) {
      text = enumeration->getIntegerType().getCanonicalType().getAsString();
      text += enumeration->isScoped() ? " scoped" : "";
      description = "enumeration of '" +
                    enumeration->getIntegerType().getAsString(policy) + "'";
      for (const clang::EnumConstantDecl *value : enumeration->enumerators()) {
        text += ";" + value->getName().str() + "=" +
                llvm::toString(value->getInitVal(), 10);
      }
    }
    return {.kind = kind,
            .name = kind == 'C' ? tagName(tag) : tag.getQualifiedNameAsString(),
            .hash = llvm::xxh3_64bits(text),
            .place = placeOf(tag.getLocation()),
            .description = description,
            .users = {},
            .usersText = kind == 'T' ? saidOfClass(tag) : ""};
  }

  /// What the units that only name the class `tag` ask of its definition.
  [[nodiscard]] std::string saidOfClass(const clang::TagDecl &tag) const {
    std::string said =
        isAliased(llvm::dyn_cast<clang::CXXRecordDecl>(&tag)) ? "aliased" : "";
    if (const auto found = unfit.find(tag.getQualifiedNameAsString());
        found != unfit.end())
      said += found->second;
    return said;
  }

  /// A type as the source says it, with WeaveC's macros where Clang prints
  /// `[[clang::annotate_type(...)]]`.
  std::string written(clang::QualType type) const {
    const clang::QualType plain = type.getUnqualifiedType();
    std::string text;
    if (const auto *pointer = plain->getAs<clang::PointerType>();
        pointer != nullptr && plain->getAs<clang::TypedefType>() == nullptr &&
        !plain->isFunctionPointerType()) {
      text = written(pointer->getPointeeType());
      text += text.ends_with('*') ? "*" : " *";
    } else {
      text = plain.getAsString(policy);
      const llvm::StringRef raw = " [[clang::annotate_type(...)]]";
      for (std::size_t at = text.find(raw); at != std::string::npos;
           at = text.find(raw))
        text.erase(at, raw.size());
    }
    if (const std::string qualifiers =
            type.getLocalQualifiers().getAsString(policy);
        !qualifiers.empty())
      text = text.ends_with('*') ? text + qualifiers : qualifiers + " " + text;
    // (In the source's order: the outermost sugar is the last one written.)
    const std::vector<TypeAnnotation> annotations = annotationsOf(type, ast);
    for (const TypeAnnotation &annotation : llvm::reverse(annotations)) {
      text += (text.ends_with('*') ? "WEAVEC_" : " WEAVEC_") +
              annotation.name.drop_front(7).upper();
      if (!annotation.argument.empty())
        text += "(" + annotation.argument + ")";
    }
    return text;
  }

  std::string describe(const clang::FunctionDecl &function) const {
    std::string text = written(function.getReturnType()) + " " +
                       function.getQualifiedNameAsString() + "(";
    bool first = true;
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      text += (first ? "" : ", ") +
              written(parameter->getType().getUnqualifiedType());
      if (parameter->hasAttr<clang::LifetimeBoundAttr>())
        text += " WEAVEC_LIFETIMEBOUND";
      first = false;
    }
    if (function.isVariadic())
      text += first ? "..." : ", ...";
    text += ')';
    if (saysNoReturn(function))
      text = "[[noreturn]] " + text;
    return text;
  }
};

} // namespace

std::string recordDefinitions(clang::ASTContext &ast, const SafeUnit &unit) {
  // A unit compiled with -fweavec-safe is a safe unit with or without a
  // function (a file of globals), and a WEAVEC_SAFE function makes one.
  const bool safe = !unit.definedSafe.empty() || unit.defined;
  // (A unit of guarded code has a record where it has an object.)
  if (!safe && !unit.annotates && !unit.check)
    return {};
  Recorder recorder(ast, unit);
  if (safe)
    recorder.TraverseDecl(ast.getTranslationUnitDecl());
  recorder.foreign(unit);
  return recorder.text(safe ? DefinitionsSafeUnit : 0);
}

//===----------------------------------------------------------------------===//
// The section
//===----------------------------------------------------------------------===//

void guard::emitDefinitions(ModuleContext &module) {
  if (module.options.safe == nullptr ||
      module.options.safe->definitionRecord.empty())
    return;
  llvm::Constant *data = llvm::ConstantDataArray::getString(
      module.context, module.options.safe->definitionRecord,
      /*AddNull=*/false);
  auto *record = new llvm::GlobalVariable(
      module.module, data->getType(), /*isConstant=*/true,
      llvm::GlobalValue::PrivateLinkage, data, "__weavec.defs");
  const llvm::Triple triple(module.module.getTargetTriple());
  record->setSection(triple.isOSBinFormatMachO() ? DefinitionsSectionMachO.str()
                                                 : DefinitionsSectionELF.str());
  record->setAlignment(llvm::Align(1));
  // Not copied into a linked image: ELF's SHF_EXCLUDE (Mach-O's is the
  // section's debug attribute).
  record->setMetadata(llvm::LLVMContext::MD_exclude,
                      llvm::MDNode::get(module.context, {}));
  llvm::appendToCompilerUsed(module.module, {record});
}

//===----------------------------------------------------------------------===//
// The comparison (§5.2)
//===----------------------------------------------------------------------===//

namespace {

/// One entry as read: its key and hash, and where its strings are in the
/// section's bytes, which the comparison keeps mapped.
struct Recorded {
  char kind = 'T';
  std::uint64_t key = 0;
  std::uint64_t hash = 0;
  const char *strings = nullptr;
  std::uint32_t name = 0;
  std::uint32_t place = 0;
  std::uint32_t description = 0;
  std::uint32_t users = 0;
  /// Index into the comparison's inputs' names.
  unsigned from = 0;

  [[nodiscard]] llvm::StringRef text(std::uint32_t offset) const {
    return strings + offset;
  }
};

/// The comparison's state: the mapped inputs, their names, the entries.
struct Records {
  std::vector<llvm::object::OwningBinary<llvm::object::Binary>> binaries;
  std::vector<std::unique_ptr<llvm::object::Binary>> members;
  /// The records of LTO objects, copied out of their modules.
  std::vector<std::unique_ptr<std::string>> copies;
  std::vector<std::string> names;
  std::vector<Recorded> entries;
  DefinitionsCompared found;
  /// The input defines the allocator's symbol strongly.
  bool allocator = false;
  /// RFC 0057 §7.2: the files WeaveC compiled (a relocatable object or an
  /// LTO module with a record, a linked image with the mark of §7.3),
  /// whose symbols are read if a record names a foreign use; and the
  /// number of relocatable objects with no record.
  std::vector<const llvm::object::SymbolicFile *> ours;
  /// The bytes of the LTO objects kept in `modules` that are files of
  /// their own (an archive's members are its mapping's, in `binaries`):
  /// a module is read lazily from them.
  std::vector<std::unique_ptr<llvm::MemoryBuffer>> buffers;
  std::vector<std::unique_ptr<llvm::LLVMContext>> contexts;
  std::vector<std::unique_ptr<llvm::object::IRObjectFile>> modules;
  unsigned foreign = 0;
  /// One of them is a linked image, which has no records.
  bool image = false;
  /// The bytes of each record section read, for a partial link to join.
  std::vector<llvm::StringRef> sections;
};

/// What a read of records found: one that is whole; one that says its
/// object holds foreign code too.
constexpr unsigned RecordRead = 1;
constexpr unsigned RecordMixed = 2;

/// What one read of a link's inputs looks for.
struct Wanted {
  llvm::StringRef allocator;
};

} // namespace

/// A little-endian integer of `bytes` bytes at `at`.
static std::uint64_t little(const char *at, unsigned bytes) {
  std::uint64_t value = 0;
  for (unsigned i = 0; i < bytes; ++i)
    value |= static_cast<std::uint64_t>(static_cast<unsigned char>(at[i]))
             << (8 * i);
  return value;
}

/// The records of a section's contents; what it found (`RecordRead`,
/// `RecordMixed`).
static unsigned readRecords(llvm::StringRef contents, unsigned from,
                            Records &records) {
  constexpr std::size_t Header = DefinitionsHeader.size() + 12;
  constexpr std::size_t EntryBytes = 40;
  unsigned any = 0;
  records.sections.push_back(contents);
  while (contents.size() >= Header && contents.starts_with(DefinitionsHeader)) {
    const char *at = contents.data() + DefinitionsHeader.size();
    const std::uint64_t count = little(at, 4);
    const std::uint64_t bytes = little(at + 4, 4);
    const std::uint64_t flags = little(at + 8, 4);
    const std::uint64_t size = Header + (count * EntryBytes) + bytes;
    if (contents.size() < size)
      return any;
    const char *table = contents.data() + Header;
    const char *strings = table + (count * EntryBytes);
    // Every string ends inside the area, and every offset is into it: a
    // record that is not whole is not read.
    const auto inside = [&](const char *entry, unsigned at) {
      return little(entry + at, 4) < bytes;
    };
    bool whole = bytes != 0 && strings[bytes - 1] == '\0';
    for (std::uint64_t i = 0; whole && i < count; ++i) {
      const char *entry = table + (i * EntryBytes);
      whole = inside(entry, 4) && inside(entry, 24) && inside(entry, 28) &&
              inside(entry, 32);
    }
    if (!whole)
      return any;
    any |= RecordRead;
    if ((flags & DefinitionsMixed) != 0)
      any |= RecordMixed;
    if ((flags & DefinitionsSafeUnit) != 0)
      ++records.found.safe;
    for (std::uint64_t i = 0; i < count; ++i) {
      const char *entry = table + (i * EntryBytes);
      records.entries.push_back(
          {.kind = entry[0],
           .key = little(entry + 8, 8),
           .hash = little(entry + 16, 8),
           .strings = strings,
           .name = static_cast<std::uint32_t>(little(entry + 4, 4)),
           .place = static_cast<std::uint32_t>(little(entry + 24, 4)),
           .description = static_cast<std::uint32_t>(little(entry + 28, 4)),
           .users = static_cast<std::uint32_t>(little(entry + 32, 4)),
           .from = from});
    }
    // (A partial link pads between its inputs' sections to the alignment
    // of the next one.)
    contents = contents.drop_front(size).ltrim('\0');
  }
  return any;
}

/// The records in the definitions section of `object`, if it has one;
/// whether WeaveC compiled it: it has a record, or (a linked image) the
/// mark of an image whose every object had one (RFC 0057 §7.3).
static bool readObject(const llvm::object::ObjectFile &object, std::string from,
                       Records &records) {
  // (A record that says its object is a partial link of foreign code too
  // is read for what its safe units use; the object's definitions are not
  // WeaveC's.)
  const auto ours = [](unsigned read) {
    return (read & RecordRead) != 0 && (read & RecordMixed) == 0;
  };
  ++records.found.objects;
  const bool image = !object.isRelocatableObject();
  for (const llvm::object::SectionRef &section : object.sections()) {
    llvm::Expected<llvm::StringRef> name = section.getName();
    if (!name) {
      llvm::consumeError(name.takeError());
      continue;
    }
    if (image &&
        (*name == ImageMarkSectionMachO || *name == ImageMarkSectionELF)) {
      records.image = true;
      return true;
    }
    if (*name != DefinitionsSectionName && *name != DefinitionsSectionELF)
      continue;
    llvm::Expected<llvm::StringRef> contents = section.getContents();
    if (!contents) {
      llvm::consumeError(contents.takeError());
      continue;
    }
    records.names.push_back(std::move(from));
    return ours(readRecords(
        *contents, static_cast<unsigned>(records.names.size() - 1), records));
  }
  return false;
}

/// Whether `file` defines `symbol` as a strong global.
static bool definesStrongly(const llvm::object::SymbolicFile &file,
                            llvm::StringRef symbol) {
  std::string name;
  for (const llvm::object::BasicSymbolRef &each : file.symbols()) {
    llvm::Expected<std::uint32_t> flags = each.getFlags();
    if (!flags) {
      llvm::consumeError(flags.takeError());
      continue;
    }
    if ((*flags & llvm::object::BasicSymbolRef::SF_Undefined) != 0 ||
        (*flags & llvm::object::BasicSymbolRef::SF_Global) == 0 ||
        (*flags & llvm::object::BasicSymbolRef::SF_Weak) != 0)
      continue;
    name.clear();
    llvm::raw_string_ostream os(name);
    if (llvm::Error error = each.printName(os)) {
      llvm::consumeError(std::move(error));
      continue;
    }
    if (name == symbol)
      return true;
  }
  return false;
}

/// What a link wants of one of its objects, or of an archive's member: its
/// records, and whether a relocatable one (not a linked image, whose
/// definitions are its own) defines the allocator.
static void readFile(const llvm::object::Binary &binary, std::string from,
                     const Wanted &wanted, Records &records) {
  const auto *file = llvm::dyn_cast<llvm::object::SymbolicFile>(&binary);
  if (file == nullptr)
    return;
  const auto *object = llvm::dyn_cast<llvm::object::ObjectFile>(file);
  if (!wanted.allocator.empty() && !records.allocator &&
      (object == nullptr || object->isRelocatableObject()))
    records.allocator = definesStrongly(*file, wanted.allocator);
  if (object == nullptr)
    return;
  if (readObject(*object, std::move(from), records))
    records.ours.push_back(file);
  else if (object->isRelocatableObject())
    ++records.foreign;
}

/// An LTO object (bitcode): what it defines, from its symbol table, and its
/// record, from its module's `__weavec.defs` (the module is read lazily:
/// its functions' code is not).
static void readBitcode(llvm::MemoryBufferRef buffer, const std::string &from,
                        const Wanted &wanted, Records &records) {
  auto context = std::make_unique<llvm::LLVMContext>();
  llvm::Expected<std::unique_ptr<llvm::object::IRObjectFile>> file =
      llvm::object::IRObjectFile::create(buffer, *context);
  if (!file) {
    llvm::consumeError(file.takeError());
    return;
  }
  readFile(**file, from, wanted, records);
  ++records.found.objects;
  bool recorded = false;
  for (const llvm::Module &module : (*file)->modules())
    for (const llvm::GlobalVariable &global : module.globals()) {
      const llvm::StringRef section = global.getSection();
      if (!global.hasInitializer() || (section != DefinitionsSectionMachO &&
                                       section != DefinitionsSectionELF))
        continue;
      const auto *data =
          llvm::dyn_cast<llvm::ConstantDataSequential>(global.getInitializer());
      if (data == nullptr)
        continue;
      // The record outlives the module's context: a copy of its own.
      records.copies.push_back(
          std::make_unique<std::string>(data->getRawDataValues()));
      records.names.push_back(from);
      recorded |= readRecords(*records.copies.back(),
                              static_cast<unsigned>(records.names.size() - 1),
                              records) == RecordRead;
    }
  if (!recorded) {
    ++records.foreign;
    return;
  }
  // RFC 0057 §7.2: its symbols may be asked for.
  records.ours.push_back(file->get());
  records.modules.push_back(std::move(*file));
  records.contexts.push_back(std::move(context));
}

/// Reads `path`: an object, a linked image or each member of an archive.
static void readInput(const std::string &path, const Wanted &wanted,
                      Records &records) {
  if (!llvm::sys::fs::is_regular_file(path))
    return;
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> buffer =
      llvm::MemoryBuffer::getFile(path, /*IsText=*/false,
                                  /*RequiresNullTerminator=*/false);
  if (!buffer)
    return;
  if (llvm::identify_magic((*buffer)->getBuffer()) ==
      llvm::file_magic::bitcode) {
    const std::size_t kept = records.modules.size();
    readBitcode((*buffer)->getMemBufferRef(), path, wanted, records);
    // (A module kept for its symbols reads them from these bytes.)
    if (records.modules.size() != kept)
      records.buffers.push_back(std::move(*buffer));
    return;
  }
  llvm::Expected<std::unique_ptr<llvm::object::Binary>> binary =
      llvm::object::createBinary((*buffer)->getMemBufferRef());
  if (!binary) {
    llvm::consumeError(binary.takeError());
    return;
  }
  records.binaries.emplace_back(std::move(*binary), std::move(*buffer));
  const llvm::object::Binary *read = records.binaries.back().getBinary();
  if (llvm::isa<llvm::object::SymbolicFile>(read)) {
    readFile(*read, path, wanted, records);
    return;
  }
  const auto *archive = llvm::dyn_cast<llvm::object::Archive>(read);
  if (archive == nullptr)
    return;
  llvm::Error error = llvm::Error::success();
  for (const llvm::object::Archive::Child &child : archive->children(error)) {
    llvm::Expected<llvm::StringRef> name = child.getName();
    std::string from =
        path + "(" + (name ? name->str() : std::string("?")) + ")";
    if (!name)
      llvm::consumeError(name.takeError());
    // A thin LTO archive's members are bitcode.
    if (llvm::Expected<llvm::MemoryBufferRef> bytes =
            child.getMemoryBufferRef()) {
      if (llvm::identify_magic(bytes->getBuffer()) ==
          llvm::file_magic::bitcode) {
        readBitcode(*bytes, from, wanted, records);
        continue;
      }
    } else {
      llvm::consumeError(bytes.takeError());
    }
    llvm::Expected<std::unique_ptr<llvm::object::Binary>> member =
        child.getAsBinary();
    if (!member) {
      llvm::consumeError(member.takeError());
      continue;
    }
    records.members.push_back(std::move(*member));
    readFile(*records.members.back(), std::move(from), wanted, records);
  }
  llvm::consumeError(std::move(error));
}

/// The function's name in its description, `<result> <name>(<parameters>)`:
/// what comes before the parameters, whose types and annotations have
/// parentheses of their own, as the result's may.
static llvm::StringRef functionName(llvm::StringRef description) {
  std::size_t at = description.rfind(')');
  if (at == llvm::StringRef::npos)
    return description;
  for (unsigned depth = 1; depth != 0 && at != 0;) {
    --at;
    if (description[at] == ')')
      ++depth;
    else if (description[at] == '(')
      --depth;
  }
  return description.take_front(at).rsplit(' ').second;
}

/// The comparison of what each input's read found.
static DefinitionsCompared compareRecords(std::vector<Records> &each,
                                          bool compare,
                                          std::vector<LinkError> &errors);
/// RFC 0057 §7.2: the foreign uses of the inputs' records, each looked for
/// among what the inputs WeaveC compiled define (or, for units that have no
/// objects yet, what `defined` knows).
static ForeignChecked checkForeignUses(const std::vector<Records> &each,
                                       bool counts, bool partial,
                                       std::vector<LinkError> &errors,
                                       DefinedSymbol defined = nullptr);

/// Compares one entry with those met before of its kind and name.
static void checkThreadUses(const std::vector<Records> &each,
                            llvm::ArrayRef<llvm::StringRef> names,
                            DefinitionsCompared &found,
                            std::vector<LinkError> &errors);
static void checkThreadMembers(const std::vector<Records> &each,
                               llvm::ArrayRef<llvm::StringRef> names,
                               DefinitionsCompared &found,
                               std::vector<LinkError> &errors);
static void checkSent(const std::vector<Records> &each,
                      llvm::ArrayRef<llvm::StringRef> names,
                      DefinitionsCompared &found,
                      std::vector<LinkError> &errors);
static void checkDerivedClasses(const std::vector<Records> &each,
                                llvm::ArrayRef<llvm::StringRef> names,
                                DefinitionsCompared &found,
                                std::vector<LinkError> &errors);
static void checkNamedAliased(const std::vector<Records> &each,
                              llvm::ArrayRef<llvm::StringRef> names,
                              DefinitionsCompared &found,
                              std::vector<LinkError> &errors);
static void checkNamedClasses(const std::vector<Records> &each,
                              llvm::ArrayRef<llvm::StringRef> names, bool whole,
                              DefinitionsCompared &found,
                              std::vector<LinkError> &errors);
static std::vector<llvm::StringRef>
inputNames(const std::vector<Records> &each);
static void compareEntry(
    const Recorded &entry, llvm::ArrayRef<const Recorded *> seen,
    llvm::DenseMap<std::uint64_t, llvm::SmallVector<const Recorded *, 2>> &more,
    llvm::DenseSet<std::uint64_t> &reported,
    llvm::ArrayRef<llvm::StringRef> names, DefinitionsCompared &found,
    std::vector<LinkError> &errors);

/// What the error says the two places disagree on.
static llvm::StringRef what(char kind) {
  return kind == 'F' || kind == 'G' ? "declared" : "defined";
}

/// Whether two C tags' comma-separated users share one.
static bool shareUser(llvm::StringRef a, llvm::StringRef b) {
  llvm::SmallVector<llvm::StringRef, 4> left;
  a.split(left, ',', -1, /*KeepEmpty=*/false);
  while (!b.empty()) {
    const auto [user, rest] = b.split(',');
    b = rest;
    if (!user.empty() && llvm::is_contained(left, user))
      return true;
  }
  return false;
}

LinkRead readLink(llvm::ArrayRef<std::string> inputs, const LinkWanted &want,
                  llvm::raw_ostream &errors) {
  const bool compare = want.compare;
  const bool counts = want.counts;
  const llvm::StringRef allocator = want.allocator;
  // Each input read once, on its own (in parallel: reading is the cost),
  // then their entries in the link's order.
  const Wanted wanted{.allocator = allocator};
  std::vector<Records> each(inputs.size());
  llvm::parallelFor(0, inputs.size(), [&](std::size_t i) {
    readInput(inputs[i], wanted, each[i]);
  });
  LinkRead read;
  for (std::size_t i = 0; i < each.size(); ++i)
    if (each[i].allocator) {
      read.allocator = inputs[i];
      break;
    }
  std::vector<LinkError> found;
  read.definitions = compareRecords(each, compare, found);
  read.foreign = checkForeignUses(each, counts, want.partial, found);
  // (Another image may define it.)
  if (!want.partial && compare &&
      llvm::none_of(each, [](const Records &one) { return one.image; }))
    checkNamedClasses(each, inputNames(each), /*whole=*/true, read.definitions,
                      found);
  for (const LinkError &error : found) {
    errors << (error.input.empty() ? llvm::StringRef("weavec-cc")
                                   : llvm::StringRef(error.input))
           << ": error: " << error.message << " [weavec-safe:" << error.rule
           << "]\n";
    for (const LinkError::Note &note : error.notes)
      errors << (note.place.empty() ? llvm::StringRef("weavec-cc")
                                    : llvm::StringRef(note.place))
             << ": note: " << note.message << '\n';
    if (error.rule == "foreign-call")
      errors << "note: 'weavec explain foreign-call' explains this "
                "rule\n";
  }
  if (want.join)
    for (const Records &one : each)
      for (const llvm::StringRef section : one.sections)
        read.joined += section;
  return read;
}

/// The records of units that have no objects, as a link reads objects'.
static std::vector<Records> readUnits(UnitRecords records) {
  std::vector<Records> each(records.size());
  for (std::size_t i = 0; i < records.size(); ++i) {
    each[i].names.push_back(records[i].first);
    std::ignore = readRecords(records[i].second, 0, each[i]);
  }
  return each;
}

std::vector<std::string> sharedFunctions(llvm::StringRef record) {
  Records records;
  std::ignore = readRecords(record, 0, records);
  std::vector<std::string> names;
  for (const Recorded &entry : records.entries) {
    if (entry.kind != 'F')
      continue;
    std::string symbol = entry.text(entry.name).str();
    llvm::ItaniumPartialDemangler demangled;
    if (llvm::StringRef(symbol).starts_with("_Z") &&
        !demangled.partialDemangle(symbol.c_str()) && demangled.isFunction())
      if (char *name = demangled.getFunctionName(nullptr, nullptr);
          name != nullptr) {
        symbol = name;
        // (The demangler's, made by malloc.)
        // NOLINTNEXTLINE(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory)
        std::free(name);
      }
    names.push_back(std::move(symbol));
  }
  return names;
}

std::vector<LinkError> disagreements(UnitRecords records) {
  std::vector<Records> each = readUnits(records);
  std::vector<LinkError> errors;
  std::ignore = compareRecords(each, /*compare=*/true, errors);
  return errors;
}

std::vector<LinkError> undefinedUses(UnitRecords records,
                                     DefinedSymbol defined) {
  std::vector<Records> each = readUnits(records);
  std::vector<LinkError> errors;
  // (This numbers the units' names, by which the uses give theirs.)
  DefinitionsCompared compared =
      compareRecords(each, /*compare=*/false, errors);
  std::ignore = checkForeignUses(each, /*counts=*/false, /*partial=*/false,
                                 errors, defined);
  checkNamedClasses(each, inputNames(each), /*whole=*/true, compared, errors);
  return errors;
}

/// The symbols of `file` that are defined and global, each without the
/// `_` Mach-O puts before a C name, given to `defined`.
static void definedSymbols(const llvm::object::SymbolicFile &file,
                           llvm::function_ref<void(llvm::StringRef)> defined) {
  bool underscore = false;
  if (const auto *object = llvm::dyn_cast<llvm::object::ObjectFile>(&file))
    underscore = object->isMachO();
  else if (const auto *ir = llvm::dyn_cast<llvm::object::IRObjectFile>(&file))
    underscore = llvm::Triple(ir->getTargetTriple()).isOSBinFormatMachO();
  std::string name;
  for (const llvm::object::BasicSymbolRef &each : file.symbols()) {
    llvm::Expected<std::uint32_t> flags = each.getFlags();
    if (!flags) {
      llvm::consumeError(flags.takeError());
      continue;
    }
    if ((*flags & llvm::object::BasicSymbolRef::SF_Undefined) != 0 ||
        (*flags & llvm::object::BasicSymbolRef::SF_Global) == 0)
      continue;
    name.clear();
    llvm::raw_string_ostream os(name);
    if (llvm::Error error = each.printName(os)) {
      llvm::consumeError(std::move(error));
      continue;
    }
    llvm::StringRef symbol = name;
    if (underscore)
      symbol.consume_front("_");
    // (An ELF symbol's version is not part of the name a unit uses.)
    defined(symbol.split('@').first);
  }
}

static ForeignChecked checkForeignUses(const std::vector<Records> &each,
                                       bool counts, bool partial,
                                       std::vector<LinkError> &errors,
                                       DefinedSymbol defined) {
  ForeignChecked checked;
  // The uses by symbol, in the link's order; the first names the input.
  struct Use {
    const Recorded *first = nullptr;
    llvm::StringRef input;
    std::uint64_t places = 0;
    bool defined = false;
    /// What a unit's code that is not checked for it says of the symbol:
    /// nothing crosses (`N`), or a pointer does and it is called from code
    /// that is not safe (`U`).
    bool uncrossed = false;
    bool unchecked = false;
  };
  llvm::StringMap<Use> uses;
  std::vector<llvm::StringRef> order;
  llvm::StringSet<> contracts;
  unsigned foreign = 0;
  std::size_t ours = 0;
  // (The comparison made each entry's `from` an index into the inputs'
  // names joined in the link's order.)
  const std::vector<llvm::StringRef> names = inputNames(each);
  for (const Records &one : each) {
    foreign += one.foreign;
    ours += one.ours.size();
    for (const Recorded &entry : one.entries) {
      const llvm::StringRef name = entry.text(entry.name);
      if (entry.kind == 'K') {
        contracts.insert(name);
      } else if (entry.kind == 'N' || entry.kind == 'U') {
        // (Counted only for the summary line: another unit of the link may
        // define the function, which its symbols say.)
        if (counts)
          (entry.kind == 'N' ? uses[name].uncrossed : uses[name].unchecked) =
              true;
      } else if (entry.kind == 'X') {
        const auto [found, added] = uses.try_emplace(name);
        if (found->second.first == nullptr) {
          found->second.first = &entry;
          found->second.input =
              entry.from < names.size() ? names[entry.from] : "";
          order.push_back(found->first());
        }
        llvm::SmallVector<llvm::StringRef, 4> fields;
        entry.text(entry.users).split(fields, '\t');
        std::uint64_t places = 1;
        if (fields.size() > 2)
          (void)fields[2].getAsInteger(10, places);
        found->second.places += places;
      }
    }
  }
  checked.expected = static_cast<unsigned>(order.size());
  checked.contracts = contracts.size();
  checked.whole = foreign == 0 && ours != 0;
  // (A partial link's object carries its inputs' records: the link of the
  // image looks for what they use.)
  if (uses.empty() || partial)
    return checked;
  // Only now are symbols read, and only those of the inputs WeaveC
  // compiled: a definition anywhere else is foreign, as none is.
  std::vector<const llvm::object::SymbolicFile *> files;
  for (const Records &one : each)
    files.insert(files.end(), one.ours.begin(), one.ours.end());
  std::vector<std::vector<llvm::StringRef>> definedBy(files.size());
  llvm::parallelFor(0, files.size(), [&](std::size_t i) {
    definedSymbols(*files[i], [&](llvm::StringRef symbol) {
      const auto found = uses.find(symbol);
      if (found != uses.end())
        definedBy[i].push_back(found->first());
    });
  });
  for (const std::vector<llvm::StringRef> &symbols : definedBy)
    for (const llvm::StringRef symbol : symbols)
      uses[symbol].defined = true;
  for (const auto &use : uses) {
    if (use.second.defined || use.second.first != nullptr)
      continue;
    if (use.second.unchecked)
      ++checked.unchecked;
    else if (use.second.uncrossed)
      ++checked.uncrossed;
  }
  for (const llvm::StringRef symbol : order) {
    const Use &use = uses[symbol];
    if (use.defined)
      continue;
    const Recorded &entry = *use.first;
    llvm::SmallVector<llvm::StringRef, 4> fields;
    entry.text(entry.users).split(fields, '\t');
    const llvm::StringRef kind = !fields.empty() ? fields[0] : "call";
    const llvm::StringRef caller = fields.size() > 1 ? fields[1] : "";
    const llvm::StringRef shown = fields.size() > 3 ? fields[3] : symbol;
    if (defined && defined(symbol, shown))
      continue;
    ++checked.missing;
    const std::string place = entry.text(entry.place).str();
    const std::string proposal = entry.text(entry.description).str();
    const std::string named = "'" + shown.str() + "'";
    LinkError error;
    error.rule = "foreign-call";
    error.input = use.input.str();
    llvm::StringRef done = "called";
    llvm::StringRef verb = "call";
    if (kind == "global") {
      error.message = named + " is named by safe code";
      done = "named";
      verb = "name";
    } else if (kind == "address") {
      error.message = "the address of " + named + " is taken by safe code";
      done = "taken";
      verb = "take";
    } else {
      error.message = named + " is called by safe code";
    }
    error.message += " and no code WeaveC compiled defines it";
    std::string here = done.str() + " here";
    if (!caller.empty())
      here += ", in '" + caller.str() + "'";
    if (use.places > 1)
      here += " (and " + std::to_string(use.places - 1) + " more place" +
              (use.places == 2 ? "" : "s") + ")";
    error.notes.push_back(
        {.place = place, .message = std::move(here), .input = error.input});
    error.notes.push_back(
        {.place = place,
         .message =
             (kind == "global" ? std::string("say what it points to")
                               : std::string("say what it does with what it is "
                                             "given")) +
             ": '" + proposal +
             "'; or compile its library with weavec-cc; or " + verb.str() +
             " it from a function that is not safe",
         .input = error.input});
    errors.push_back(std::move(error));
  }
  return checked;
}

static DefinitionsCompared compareRecords(std::vector<Records> &each,
                                          bool compare,
                                          std::vector<LinkError> &errors) {
  // The entries stay where each input's read put them: the comparison
  // walks them in the link's order, naming their inputs from `names`.
  DefinitionsCompared found;
  std::vector<llvm::StringRef> names;
  std::size_t total = 0;
  for (Records &one : each) {
    const auto offset = static_cast<unsigned>(names.size());
    for (const std::string &name : one.names)
      names.emplace_back(name);
    for (Recorded &entry : one.entries)
      entry.from += offset;
    total += one.entries.size();
    found.objects += one.found.objects;
    found.safe += one.found.safe;
  }
  // For each kind and name, the first entry met; `more` holds the first
  // entry of each other hash met (none, unless the units disagree) and,
  // for C's tags, each other entry, which only those that share a user
  // are compared with.
  llvm::DenseMap<std::uint64_t, const Recorded *> first;
  first.reserve(static_cast<unsigned>(total));
  llvm::DenseMap<std::uint64_t, llvm::SmallVector<const Recorded *, 2>> more;
  llvm::DenseSet<std::uint64_t> reported;
  llvm::SmallVector<const Recorded *, 4> seen;
  if (!compare)
    return found;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries) {
      // (RFC 0057: the foreign uses are the link check's.)
      if (entry.kind != 'T' && entry.kind != 'F' && entry.kind != 'G' &&
          entry.kind != 'C')
        continue;
      const auto [met, inserted] = first.try_emplace(entry.key, &entry);
      if (inserted) {
        if (entry.kind == 'T' || entry.kind == 'C')
          ++found.types;
        else if (entry.kind == 'F')
          ++found.functions;
        else
          ++found.globals;
        continue;
      }
      // The common case: one more unit that agrees with the first.
      if (entry.kind != 'C' && met->second->hash == entry.hash)
        continue;
      seen.assign({met->second});
      const auto others = more.find(entry.key);
      if (others != more.end())
        seen.append(others->second.begin(), others->second.end());
      compareEntry(entry, seen, more, reported, names, found, errors);
    }
  checkThreadUses(each, names, found, errors);
  checkThreadMembers(each, names, found, errors);
  checkSent(each, names, found, errors);
  checkDerivedClasses(each, names, found, errors);
  checkNamedAliased(each, names, found, errors);
  checkNamedClasses(each, names, /*whole=*/false, found, errors);
  return found;
}

/// RFC 0046, amendment 73: the classes that a unit only names, and whose
/// objects its threads send or share, are safe for it where they are defined;
/// `whole`: and some unit, of all there are, defines each.
static void checkNamedClasses(const std::vector<Records> &each,
                              llvm::ArrayRef<llvm::StringRef> names, bool whole,
                              DefinitionsCompared &found,
                              std::vector<LinkError> &errors) {
  // (By the class's name: the number of what is asked, and where.)
  std::map<std::string, std::map<std::string, const Recorded *>> relied;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries) {
      llvm::StringRef name = entry.text(entry.name);
      if (entry.kind != 'P' || !name.consume_back("\tnamed"))
        continue;
      const auto [of, which] = name.rsplit('\t');
      relied[of.str()].try_emplace(which.str(), &entry);
    }
  if (relied.empty())
    return;
  llvm::StringSet<> defined;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries) {
      if (entry.kind != 'T')
        continue;
      const auto use = relied.find(entry.text(entry.name).str());
      if (use == relied.end() || !defined.insert(use->first).second || whole)
        continue;
      llvm::SmallVector<llvm::StringRef, 6> parts;
      entry.text(entry.users).split(parts, ';', -1, /*KeepEmpty=*/false);
      for (const llvm::StringRef part : parts) {
        const auto asked = use->second.find(part.take_front(1).str());
        if (asked == use->second.end())
          continue;
        const Recorded &shares = *asked->second;
        const bool sends = shares.text(shares.users) == "thread-send";
        const llvm::StringRef member = part.drop_front(1);
        ++found.mismatches;
        errors.push_back(
            {.rule = shares.text(shares.users).str(),
             .input = names[shares.from].str(),
             .message = "'" + use->first + "' is not safe to " +
                        (sends ? "send" : "share"),
             .notes = {
                 {.place = shares.text(shares.place).str(),
                  .message = shares.text(shares.description).str(),
                  .input = names[shares.from].str()},
                 {.place = entry.text(entry.place).str(),
                  .message =
                      "defined here: " +
                      (member.empty() ? std::string("a member")
                                      : "its member '" + member.str() + "'") +
                      (sends ? " leads to what another thread could change at "
                               "the same time; own it, or share an object of a "
                               "class that locks its members"
                             : " could be changed by two threads with no lock; "
                               "give the class a 'std::mutex' member, or make "
                               "the member a 'std::atomic'"),
                  .input = names[entry.from].str()}}});
        break;
      }
    }
  if (!whole)
    return;
  for (const auto &[name, asked] : relied) {
    if (defined.contains(name))
      continue;
    const Recorded &shares = *asked.begin()->second;
    const bool sends = shares.text(shares.users) == "thread-send";
    ++found.mismatches;
    errors.push_back(
        {.rule = shares.text(shares.users).str(),
         .input = names[shares.from].str(),
         .message = "no file that is checked defines '" + name +
                    "', so that it is not known to be safe to " +
                    (sends ? "send" : "share"),
         .notes = {{.place = shares.text(shares.place).str(),
                    .message = shares.text(shares.description).str() +
                               "; compile the file that defines it with "
                               "weavec-c++ -fweavec-safe, or guard the object "
                               "with a 'std::mutex' where it is shared",
                    .input = names[shares.from].str()}}});
  }
}

/// The names of the inputs that the entries' `from` counts.
static std::vector<llvm::StringRef>
inputNames(const std::vector<Records> &each) {
  std::vector<llvm::StringRef> names;
  for (const Records &one : each)
    names.insert(names.end(), one.names.begin(), one.names.end());
  return names;
}

/// RFC 0068, amendment 14: a class that a unit only declares, as
/// WEAVEC_ALIASED, is one where it is defined.
static void checkNamedAliased(const std::vector<Records> &each,
                              llvm::ArrayRef<llvm::StringRef> names,
                              DefinitionsCompared &found,
                              std::vector<LinkError> &errors) {
  std::map<std::string, const Recorded *> declared;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (entry.kind == 'O')
        declared.try_emplace(entry.text(entry.name).str(), &entry);
  if (declared.empty())
    return;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries) {
      if (entry.kind != 'T' || entry.text(entry.users).starts_with("aliased"))
        continue;
      const auto use = declared.find(entry.text(entry.name).str());
      if (use == declared.end())
        continue;
      const Recorded &says = *use->second;
      ++found.mismatches;
      errors.push_back(
          {.rule = "definition-mismatch",
           .input = names[says.from].str(),
           .message = "'" + use->first +
                      "' is declared WEAVEC_ALIASED, and its definition does "
                      "not say so",
           .notes = {{.place = says.text(says.place).str(),
                      .message = "declared here",
                      .input = names[says.from].str()},
                     {.place = entry.text(entry.place).str(),
                      .message = "defined here: write WEAVEC_ALIASED before "
                                 "its name, or remove it from the declaration",
                      .input = names[entry.from].str()}}});
      declared.erase(use);
    }
}

/// RFC 0067 amendment 23: a member of a struct in a header that one unit reads
/// without the lock, or shares with no lock, and another changes.
static void checkThreadMembers(const std::vector<Records> &each,
                               llvm::ArrayRef<llvm::StringRef> names,
                               DefinitionsCompared &found,
                               std::vector<LinkError> &errors) {
  llvm::StringMap<const Recorded *> reads;
  llvm::StringMap<const Recorded *> shared;
  std::vector<const Recorded *> changes;
  llvm::StringSet<> changed;
  // Amendment 28: a struct that a file shares and only names.
  std::map<std::string, const Recorded *> assumed;
  llvm::StringMap<const Recorded *> unshared;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (entry.kind == 'M')
        reads.try_emplace(entry.text(entry.name), &entry);
      else if (entry.kind == 'L')
        shared.try_emplace(entry.text(entry.name), &entry);
      else if (entry.kind == 'A')
        assumed.try_emplace(entry.text(entry.name).str(), &entry);
      else if (entry.kind == 'B')
        unshared.try_emplace(entry.text(entry.name), &entry);
      else if (entry.kind == 'W' &&
               changed.insert(entry.text(entry.name)).second)
        changes.push_back(&entry);
  for (const Recorded *change : changes) {
    const llvm::StringRef name = change->text(change->name);
    const auto read = reads.find(name);
    const auto share = shared.find(name.rsplit('.').first);
    if (read == reads.end() && share == shared.end())
      continue;
    const bool locked = read != reads.end();
    const Recorded &other = locked ? *read->second : *share->second;
    ++found.mismatches;
    LinkError error;
    error.rule = locked ? "lock-held" : "thread-share";
    error.input = names[(locked ? other : *change).from].str();
    error.message =
        locked ? other.text(other.description).str()
               : (change->text(change->users) +
                  " may be used by two threads at once, and the struct has "
                  "no lock")
                     .str();
    error.notes.push_back({.place = other.text(other.place).str(),
                           .message = locked
                                          ? std::string("read here")
                                          : other.text(other.description).str(),
                           .input = names[other.from].str()});
    error.notes.push_back({.place = change->text(change->place).str(),
                           .message = change->text(change->description).str(),
                           .input = names[change->from].str()});
    errors.push_back(std::move(error));
  }
  for (const auto &[name, share] : assumed) {
    const auto defined = unshared.find(name);
    if (defined == unshared.end())
      continue;
    const Recorded &other = *defined->second;
    ++found.mismatches;
    LinkError error;
    error.rule = "thread-share";
    error.input = names[share->from].str();
    error.message = (share->text(share->users) +
                     " is shared by threads, and is not safe to share")
                        .str();
    error.notes.push_back({.place = share->text(share->place).str(),
                           .message = share->text(share->description).str(),
                           .input = names[share->from].str()});
    error.notes.push_back(
        {.place = other.text(other.place).str(),
         .message = (other.text(other.description) +
                     ": give it the lock that guards them, or give each "
                     "thread its own")
                        .str(),
         .input = names[other.from].str()});
    errors.push_back(std::move(error));
  }
}

namespace {

/// RFC 0067, amendment 30: what a block goes to that becomes a `void *`, from
/// function to function, and what of that a thread takes.
class ErasedMoves {
public:
  explicit ErasedMoves(const std::vector<Records> &each) {
    for (const Records &one : each)
      for (const Recorded &entry : one.entries)
        if (entry.kind == 'J')
          taken.try_emplace(entry.text(entry.name), &entry);
        else if (entry.kind == 'E')
          moves[entry.text(entry.name)].push_back(entry.text(entry.users));
  }

  /// What a thread takes a block from that went to `first`; null: none does.
  [[nodiscard]] const Recorded *takerOf(llvm::StringRef first) const {
    llvm::StringSet<> seen;
    llvm::SmallVector<llvm::StringRef, 8> left = {first};
    seen.insert(first);
    while (!taken.empty() && !left.empty()) {
      const llvm::StringRef at = left.pop_back_val();
      if (const auto there = taken.find(at); there != taken.end())
        return there->second;
      if (const auto next = moves.find(at); next != moves.end())
        for (const llvm::StringRef to : next->second)
          if (seen.insert(to).second)
            left.push_back(to);
    }
    return nullptr;
  }

private:
  llvm::StringMap<const Recorded *> taken;
  llvm::StringMap<llvm::SmallVector<llvm::StringRef, 2>> moves;
};

} // namespace

/// The blocks of types that are not safe to send, which go to a thread so.
static void checkErased(const std::vector<Records> &each,
                        const ErasedMoves &moves,
                        llvm::ArrayRef<llvm::StringRef> names,
                        DefinitionsCompared &found,
                        std::vector<LinkError> &errors) {
  for (const Records &one : each)
    for (const Recorded &gift : one.entries) {
      const Recorded *taker =
          gift.kind == 'D' ? moves.takerOf(gift.text(gift.name)) : nullptr;
      if (taker == nullptr)
        continue;
      const auto [member, advice] = gift.text(gift.users).split('\n');
      ++found.mismatches;
      errors.push_back(
          {.rule = "thread-send",
           .input = names[gift.from].str(),
           .message = gift.text(gift.description).str(),
           .notes = {{.place = gift.text(gift.place).str(),
                      .message = "it is given here, as a 'void *'",
                      .input = names[gift.from].str()},
                     {.place = taker->text(taker->place).str(),
                      .message = taker->text(taker->description).str(),
                      .input = names[taker->from].str()},
                     {.place = member.str(),
                      .message = advice.str(),
                      .input = names[gift.from].str()}}});
    }
}

/// Amendment 31: what threads read through a pointer to `const` leads to
/// objects that no thread changes.
static void checkThreadReads(const std::vector<Records> &each,
                             const ErasedMoves &moves,
                             llvm::ArrayRef<llvm::StringRef> names,
                             DefinitionsCompared &found,
                             std::vector<LinkError> &errors) {
  llvm::StringMap<const Recorded *> read;
  // (What is in the structs that some files only name.)
  llvm::StringMap<llvm::SmallVector<const Recorded *, 1>> hidden;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (entry.kind == 'Y' && entry.text(entry.name).starts_with("="))
        hidden[entry.text(entry.name).drop_front()].push_back(&entry);
  const auto reads = [&](const Recorded &first, const Recorded &given) {
    llvm::SmallVector<const Recorded *, 4> in = {&first};
    while (!in.empty()) {
      const Recorded &entry = *in.pop_back_val();
      llvm::SmallVector<llvm::StringRef, 8> types;
      entry.text(entry.users).split(types, '\t', -1, /*KeepEmpty=*/false);
      for (const llvm::StringRef type : types)
        if (read.try_emplace(type, &given).second)
          if (const auto there = hidden.find(type); there != hidden.end())
            llvm::append_range(in, there->second);
    }
  };
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (const llvm::StringRef to = entry.text(entry.name);
          entry.kind == 'Y' && !to.starts_with("=") &&
          (to.empty() || moves.takerOf(to) != nullptr))
        reads(entry, entry);
  if (read.empty())
    return;
  // What the threads run.
  llvm::StringMap<llvm::SmallVector<const Recorded *, 1>> calls;
  llvm::StringMap<llvm::SmallVector<const Recorded *, 1>> changes;
  llvm::StringSet<> seen;
  std::vector<std::string> left;
  const auto follow = [&](const Recorded &entry) {
    llvm::SmallVector<llvm::StringRef, 8> next;
    entry.text(entry.users).split(next, '\t', -1, /*KeepEmpty=*/false);
    for (const llvm::StringRef name : next)
      if (seen.insert(name).second)
        left.push_back(name.str());
  };
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (entry.kind == 'R')
        calls[entry.text(entry.name)].push_back(&entry);
      else if (entry.kind == 'I')
        changes[entry.text(entry.name)].push_back(&entry);
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (entry.kind == 'S') {
        left.push_back(
            (entry.text(entry.name) + "@" + entry.text(entry.place)).str());
        follow(entry);
      }
  llvm::StringSet<> said;
  while (!left.empty()) {
    const std::string name = std::move(left.back());
    left.pop_back();
    if (const auto there = calls.find(name); there != calls.end())
      for (const Recorded *entry : there->second)
        follow(*entry);
    const auto there = changes.find(name);
    if (there == changes.end())
      continue;
    for (const Recorded *entry : there->second) {
      llvm::SmallVector<llvm::StringRef, 8> types;
      llvm::SmallVector<llvm::StringRef, 8> places;
      entry->text(entry->users).split(types, '\t');
      entry->text(entry->description).split(places, '\t');
      for (const auto &[type, place] : llvm::zip(types, places)) {
        const auto reader = read.find(type);
        if (reader == read.end() || !said.insert(type).second)
          continue;
        const Recorded &given = *reader->second;
        const auto [at, function] = place.split('\n');
        llvm::StringRef named = type.split('@').first;
        named.consume_front("const ");
        const std::string shown = ("'" + named + "'").str();
        const bool numbers = named.contains("' of '");
        ++found.mismatches;
        errors.push_back(
            {.rule = "thread-share",
             .input = names[entry->from].str(),
             .message =
                 (numbers ? "a thread may change what " + shown +
                                " points to, which others read, with no lock"
                          : "a thread may change an object of type " + shown +
                                " that others read, with no lock"),
             .notes = {{.place = at.str(),
                        .message =
                            ((numbers ? "it is used here through a pointer "
                                        "that may change it, in '"
                                      : "it is changed here, in '") +
                             function +
                             (numbers ? "', which a thread runs: only read it, "
                                        "through a pointer to 'const'"
                                      : "', which a thread runs"))
                                .str(),
                        .input = names[entry->from].str()},
                       {.place = given.text(given.place).str(),
                        .message =
                            "what threads are given here leads to one, through "
                            "a pointer to 'const' and then one that is not: "
                            "make that a pointer to 'const' too, or guard the "
                            "object with a lock",
                        .input = names[given.from].str()}}});
      }
    }
  }
}

static void checkSent(const std::vector<Records> &each,
                      llvm::ArrayRef<llvm::StringRef> names,
                      DefinitionsCompared &found,
                      std::vector<LinkError> &errors) {
  const ErasedMoves moves(each);
  checkErased(each, moves, names, found, errors);
  checkThreadReads(each, moves, names, found, errors);
}

/// RFC 0046, amendment 49: a class of one unit derived from one whose objects
/// another gives to threads.
static void checkDerivedClasses(const std::vector<Records> &each,
                                llvm::ArrayRef<llvm::StringRef> names,
                                DefinitionsCompared &found,
                                std::vector<LinkError> &errors) {
  std::map<std::string, const Recorded *> relied;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (entry.kind == 'P')
        relied.try_emplace(entry.text(entry.name).str(), &entry);
  if (relied.empty())
    return;
  llvm::StringSet<> said;
  for (const Records &one : each)
    for (const Recorded &unfit : one.entries) {
      if (unfit.kind != 'Q')
        continue;
      const auto use = relied.find(unfit.text(unfit.name).str());
      if (use == relied.end() || !said.insert(unfit.text(unfit.users)).second)
        continue;
      const Recorded &shares = *use->second;
      ++found.mismatches;
      errors.push_back(
          {.rule = shares.text(shares.users).str(),
           .input = names[shares.from].str(),
           .message = unfit.text(unfit.users).str(),
           .notes = {{.place = shares.text(shares.place).str(),
                      .message = shares.text(shares.description).str(),
                      .input = names[shares.from].str()},
                     {.place = unfit.text(unfit.place).str(),
                      .message = unfit.text(unfit.description).str(),
                      .input = names[unfit.from].str()}}});
    }
}

/// RFC 0067 §7: the globals that a thread of one unit reaches through the
/// functions of others.
static void checkThreadUses(const std::vector<Records> &each,
                            llvm::ArrayRef<llvm::StringRef> names,
                            DefinitionsCompared &found,
                            std::vector<LinkError> &errors) {
  std::vector<const Recorded *> starts;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (entry.kind == 'S')
        starts.push_back(&entry);
  if (starts.empty())
    return;
  llvm::StringMap<llvm::SmallVector<const Recorded *, 1>> calls;
  llvm::StringMap<llvm::SmallVector<const Recorded *, 1>> uses;
  llvm::StringMap<const Recorded *> kept;
  for (const Records &one : each)
    for (const Recorded &entry : one.entries)
      if (entry.kind == 'R')
        calls[entry.text(entry.name)].push_back(&entry);
      else if (entry.kind == 'H')
        uses[entry.text(entry.name)].push_back(&entry);
      else if (entry.kind == 'V')
        kept.try_emplace(entry.text(entry.name), &entry);
  std::set<std::pair<std::string, std::string>> said;
  for (const Recorded *start : starts) {
    llvm::StringSet<> seen;
    std::vector<llvm::StringRef> left;
    const auto follow = [&](const Recorded &entry) {
      llvm::SmallVector<llvm::StringRef, 8> next;
      entry.text(entry.users).split(next, '\t', -1, /*KeepEmpty=*/false);
      for (const llvm::StringRef name : next)
        if (seen.insert(name).second)
          left.push_back(name);
    };
    const auto check = [&](llvm::StringRef name) {
      const auto there = uses.find(name);
      if (there == uses.end())
        return;
      for (const Recorded *use : there->second) {
        // (One that is only read is as safe as the units that change it.)
        const llvm::StringRef global = use->text(use->users);
        const auto other = kept.find(global);
        if (!global.empty() && other == kept.end())
          continue;
        const std::string place = use->text(use->place).str();
        const std::string message = use->text(use->description).str();
        if (!said.emplace(place, message).second)
          continue;
        ++found.mismatches;
        LinkError error;
        error.rule = "thread-share";
        error.input = names[use->from].str();
        error.message = message;
        error.notes.push_back(
            {.place = place, .message = "used here", .input = error.input});
        error.notes.push_back(
            {.place = start->text(start->place).str(),
             .message = ("a thread that is started here runs '" +
                         start->text(start->name) + "', which reaches it")
                            .str(),
             .input = names[start->from].str()});
        if (!global.empty()) {
          const Recorded &by = *other->second;
          error.notes.push_back({.place = by.text(by.place).str(),
                                 .message = by.text(by.description).str(),
                                 .input = names[by.from].str()});
          errors.push_back(std::move(error));
          continue;
        }
        error.notes.push_back(
            {.place = "",
             .message = "put it in a struct with the lock that guards it, make "
                        "it '_Atomic' or 'const', or '_Thread_local' if each "
                        "thread is to have its own",
             .input = ""});
        errors.push_back(std::move(error));
      }
    };
    follow(*start);
    check((start->text(start->name) + "@" + start->text(start->place)).str());
    while (!left.empty()) {
      const llvm::StringRef name = left.back();
      left.pop_back();
      if (const auto there = calls.find(name); there != calls.end())
        for (const Recorded *entry : there->second)
          follow(*entry);
      check(name);
    }
  }
}

/// Compares one entry with those met before of its kind and name.
static void compareEntry(
    const Recorded &entry, llvm::ArrayRef<const Recorded *> seen,
    llvm::DenseMap<std::uint64_t, llvm::SmallVector<const Recorded *, 2>> &more,
    llvm::DenseSet<std::uint64_t> &reported,
    llvm::ArrayRef<llvm::StringRef> names, DefinitionsCompared &found,
    std::vector<LinkError> &errors) {
  const Recorded *against = nullptr;
  bool same = false;
  for (const Recorded *other : seen) {
    if (entry.kind == 'C' &&
        !shareUser(entry.text(entry.users), other->text(other->users)))
      continue;
    if (other->hash == entry.hash) {
      same = true;
      if (entry.kind != 'C')
        break;
      continue;
    }
    against = other;
    break;
  }
  if (entry.kind == 'C' || !same)
    more[entry.key].push_back(&entry);
  if (against == nullptr || !reported.insert(entry.key).second)
    return;
  ++found.mismatches;
  llvm::StringRef shown = entry.text(entry.name);
  if (entry.kind == 'F') {
    // A function is named by its qualified name, not its symbol.
    const llvm::StringRef description = entry.text(entry.description);
    shown = functionName(description);
  }
  LinkError error;
  error.rule = "definition-mismatch";
  error.message = "'" + shown.str() + "' is " + what(entry.kind).str() +
                  " differently in two safe units";
  for (const Recorded *side : {against, &entry}) {
    const llvm::StringRef quote =
        side->kind == 'F' || side->kind == 'G' ? "'" : "";
    error.notes.push_back(
        {.place = side->text(side->place).str(),
         .message = ("here it is " + quote + side->text(side->description) +
                     quote + " (" + names[side->from] + ")")
                        .str(),
         .input = names[side->from].str()});
  }
  const bool type = entry.kind != 'F' && entry.kind != 'G';
  error.notes.push_back(
      {.place = "",
       .message = type ? "a program has one definition of each name: put a "
                         "type only one file uses in an unnamed namespace, or "
                         "define it in one header both include"
                       : "declare it once, in a header that both files "
                         "include, with its annotations; one that is only for "
                         "this file is 'static'",
       .input = ""});
  errors.push_back(std::move(error));
}

} // namespace weavec::frontend

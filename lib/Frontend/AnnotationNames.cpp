//===- AnnotationNames.cpp - Annotations that weavec.h does not have ------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0041 amendment 41: a name that looks like an annotation and is no macro.
// The parser takes `char *WEAVEC_CSTR name` for a declaration of `WEAVEC_CSTR`
// and says "expected ')'", and then that `name` is not declared, for every
// use. This says which name was meant, before the parser sees it, and ends the
// compile there: nothing that follows is an error of the program's own.
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/SafeCheck.h"

#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/IdentifierTable.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Lex/Lexer.h"
#include "clang/Lex/Preprocessor.h"
#include "clang/Lex/Token.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSet.h"

#include <array>
#include <optional>
#include <string>
#include <utility>

namespace weavec::frontend {

namespace {

/// How every annotation begins.
constexpr llvm::StringLiteral Prefix = "WEAVEC_";

/// What may follow the parameters of a function.
constexpr std::array<llvm::StringLiteral, 12> AfterParameters{
    "const", "volatile",      "noexcept", "override", "final", "requires",
    "try",   "__attribute__", "asm",      "__asm__",  "throw", "mutable"};

/// A word that others use for what an annotation says.
struct Synonym {
  /// The word, which stands alone in the name or beside others.
  llvm::StringLiteral word;
  /// The annotation, without its prefix; empty if none is needed.
  llvm::StringLiteral means;
  /// What the note says.
  llvm::StringLiteral text;
};

/// The first that is in a name decides.
constexpr std::array Synonyms{
    Synonym{.word = "NONNULL",
            .means = "",
            .text =
                "write nothing: an access through a pointer that is null stops "
                "the program"},
    Synonym{.word = "NOT_NULL",
            .means = "",
            .text =
                "write nothing: an access through a pointer that is null stops "
                "the program"},
    Synonym{.word = "NULLABLE",
            .means = "",
            .text = "write nothing: any pointer may be null"},
    Synonym{.word = "NOESCAPE",
            .means = "",
            .text =
                "write nothing: a function keeps a parameter only if it says "
                "'WEAVEC_ESCAPES'"},
    Synonym{.word = "NO_ESCAPE",
            .means = "",
            .text =
                "write nothing: a function keeps a parameter only if it says "
                "'WEAVEC_ESCAPES'"},
    Synonym{
        .word = "SINGLE",
        .means = "",
        .text =
            "write nothing: the bound of a pointer without an annotation is "
            "found when the program runs"},
    Synonym{.word = "CSTR",
            .means = "NULL_TERMINATED",
            .text = "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{.word = "CSTRING",
            .means = "NULL_TERMINATED",
            .text = "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{.word = "STRING",
            .means = "NULL_TERMINATED",
            .text = "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{.word = "NUL",
            .means = "NULL_TERMINATED",
            .text = "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{.word = "TERMINATED",
            .means = "NULL_TERMINATED",
            .text = "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{.word = "END",
            .means = "ENDED_BY",
            .text = "a pointer to an array's end bounds another with "
                    "'WEAVEC_ENDED_BY(end)'"},
    Synonym{.word = "BYTES",
            .means = "SIZED_BY",
            .text = "a number of bytes is 'WEAVEC_SIZED_BY(size)'"},
    Synonym{.word = "SIZE",
            .means = "SIZED_BY",
            .text = "a number of bytes is 'WEAVEC_SIZED_BY(size)'"},
    Synonym{.word = "SIZED",
            .means = "SIZED_BY",
            .text = "a number of bytes is 'WEAVEC_SIZED_BY(size)'"},
    Synonym{.word = "COUNTED",
            .means = "COUNTED_BY",
            .text = "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{.word = "COUNT",
            .means = "COUNTED_BY",
            .text = "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{.word = "LEN",
            .means = "COUNTED_BY",
            .text = "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{.word = "LENGTH",
            .means = "COUNTED_BY",
            .text = "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{.word = "ARRAY",
            .means = "COUNTED_BY",
            .text = "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{.word = "LIFETIME",
            .means = "LIFETIMEBOUND",
            .text = "a parameter that the result points into is "
                    "'WEAVEC_LIFETIMEBOUND'"},
    Synonym{.word = "BORROW",
            .means = "BORROWED",
            .text = "a member that points to what something else owns is "
                    "'WEAVEC_BORROWED'"},
    Synonym{.word = "BORROWS",
            .means = "BORROWED",
            .text = "a member that points to what something else owns is "
                    "'WEAVEC_BORROWED'"},
    Synonym{.word = "OWNER",
            .means = "OWNED",
            .text = "a pointer that releases its block is 'WEAVEC_OWNED'"},
    Synonym{.word = "OWNS",
            .means = "OWNED",
            .text = "a pointer that releases its block is 'WEAVEC_OWNED'"},
    Synonym{.word = "OWNERSHIP",
            .means = "OWNED",
            .text =
                "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{.word = "TAKES",
            .means = "OWNED",
            .text =
                "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{.word = "CONSUMES",
            .means = "OWNED",
            .text =
                "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{.word = "CONSUMED",
            .means = "OWNED",
            .text =
                "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{.word = "MOVED",
            .means = "OWNED",
            .text =
                "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{.word = "MOVES",
            .means = "OWNED",
            .text =
                "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{.word = "RELEASES",
            .means = "OWNED",
            .text =
                "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{.word = "FREES",
            .means = "OWNED",
            .text =
                "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{.word = "ESCAPING",
            .means = "ESCAPES",
            .text = "a parameter that the function keeps is 'WEAVEC_ESCAPES'"},
    Synonym{.word = "KEEPS",
            .means = "ESCAPES",
            .text = "a parameter that the function keeps is 'WEAVEC_ESCAPES'"},
    Synonym{.word = "TRUSTED",
            .means = "UNSAFE",
            .text =
                "a function or a block that is not checked is 'WEAVEC_UNSAFE'"},
    Synonym{.word = "UNCHECKED",
            .means = "UNSAFE",
            .text =
                "a function or a block that is not checked is 'WEAVEC_UNSAFE'"},
    Synonym{
        .word = "GUARDED_BY",
        .means = "LOCKED",
        .text =
            "a value that a lock guards needs no annotation in a struct with "
            "its lock; a function that is called under one says "
            "'WEAVEC_LOCKED(lock)'"},
};

/// A name that stands where an annotation does.
struct Unknown {
  std::string name;
  clang::SourceLocation at;
};

/// Reads the tokens as the parser gets them.
class AnnotationWatch {
public:
  explicit AnnotationWatch(clang::Preprocessor &preprocessor)
      : preprocessor(preprocessor) {}

  void read(const clang::Token &token) {
    if (token.is(clang::tok::identifier) && !stopped &&
        isUnknown(token.getIdentifierInfo()) && standsAsAnnotation(token))
      report({.name = token.getIdentifierInfo()->getName().str(),
              .at = token.getLocation()});
    beforeLast = std::exchange(last, token);
  }

private:
  /// Whether \p name begins as an annotation does, and is neither a macro nor
  /// anything that the program declared.
  static bool isUnknown(const clang::IdentifierInfo *name) {
    return name != nullptr && name->getName().starts_with(Prefix) &&
           llvm::none_of(name->getName(), llvm::isLower) &&
           !name->hasMacroDefinition() && name->getFETokenInfo() == nullptr;
  }

  /// The token after \p at, past the arguments if there are any.
  std::optional<clang::Token> after(clang::SourceLocation at) const {
    const clang::SourceManager &sources = preprocessor.getSourceManager();
    const clang::LangOptions &options = preprocessor.getLangOpts();
    std::optional<clang::Token> next =
        clang::Lexer::findNextToken(at, sources, options);
    if (!next || next->isNot(clang::tok::l_paren))
      return next;
    unsigned open = 0;
    do {
      if (next->is(clang::tok::l_paren))
        ++open;
      else if (next->is(clang::tok::r_paren))
        --open;
      next = clang::Lexer::findNextToken(next->getLocation(), sources, options);
    } while (next && open != 0 && next->isNot(clang::tok::eof));
    return next;
  }

  /// Whether \p name, which is \p token, is where an annotation goes, and not
  /// where the program declares a name of its own.
  bool standsAsAnnotation(const clang::Token &token) const {
    if (!token.getLocation().isFileID() ||
        last.isOneOf(clang::tok::kw_struct, clang::tok::kw_union,
                     clang::tok::kw_enum, clang::tok::kw_class,
                     clang::tok::kw_namespace, clang::tok::kw_typename,
                     clang::tok::kw_goto, clang::tok::coloncolon,
                     clang::tok::period, clang::tok::arrow))
      return false;
    const std::optional<clang::Token> next = after(token.getLocation());
    if (!next)
      return false;
    // `T *WEAVEC_X p`, `WEAVEC_X int f(void)`, `T *WEAVEC_X *p`. What follows
    // was not read as the parser reads it: keywords are identifiers.
    // Nor is it one if what follows ends a declaration: `int WEAVEC_F() const`.
    if (next->is(clang::tok::star) ||
        (next->is(clang::tok::raw_identifier) &&
         !llvm::is_contained(AfterParameters, next->getRawIdentifier())))
      return true;
    // `int f(void) WEAVEC_X;`, `f(void) WEAVEC_X {`.
    if (last.is(clang::tok::r_paren))
      return true;
    // A statement of its own: `WEAVEC_X;`, `WEAVEC_X {`.
    if (last.isOneOf(clang::tok::semi, clang::tok::l_brace, clang::tok::r_brace,
                     clang::tok::unknown))
      return next->isOneOf(clang::tok::semi, clang::tok::l_brace);
    // `T *p WEAVEC_X;`, `size_t n WEAVEC_X;`.
    return last.is(clang::tok::identifier) &&
           (beforeLast.isOneOf(clang::tok::star, clang::tok::amp,
                               clang::tok::ampamp, clang::tok::identifier) ||
            beforeLast.isSimpleTypeSpecifier(preprocessor.getLangOpts()));
  }

  /// The annotation that is spelled most like \p name.
  std::string nearest(llvm::StringRef name) const {
    std::string best;
    const auto limit = static_cast<unsigned>((name.size() - Prefix.size()) / 3);
    unsigned distance = limit + 1;
    for (const auto &[each, state] : preprocessor.macros()) {
      const llvm::StringRef spelled = each->getName();
      // One that ends in `_`, or names the header, is not for programs.
      if (!spelled.starts_with(Prefix) || spelled.ends_with("_") ||
          spelled.starts_with("WEAVEC_H") || !each->hasMacroDefinition())
        continue;
      const unsigned edits = name.edit_distance(spelled, true, distance);
      if (edits < distance || (edits == distance && edits <= limit &&
                               spelled < llvm::StringRef(best))) {
        distance = edits;
        best = spelled.str();
      }
    }
    return best;
  }

  /// What \p name means elsewhere.
  static const Synonym *synonymOf(llvm::StringRef name) {
    const std::string words =
        ("_" + name.drop_front(Prefix.size()) + "_").str();
    const auto *const found =
        llvm::find_if(Synonyms, [&](const Synonym &synonym) {
          return llvm::StringRef(words).contains(
              ("_" + synonym.word + "_").str());
        });
    return found == Synonyms.end() ? nullptr : &*found;
  }

  /// The other names in the file of \p at that are no annotation either.
  llvm::SmallVector<Unknown, 4> others(const Unknown &first) const {
    llvm::SmallVector<Unknown, 4> found;
    const clang::SourceManager &sources = preprocessor.getSourceManager();
    const auto [file, offset] = sources.getDecomposedLoc(first.at);
    const llvm::StringRef text = sources.getBufferData(file);
    llvm::StringSet<> seen;
    seen.insert(first.name);
    std::size_t from = offset + first.name.size();
    while ((from = text.find(Prefix, from)) != llvm::StringRef::npos) {
      const llvm::StringRef name = text.substr(from).take_while(
          [](char c) { return llvm::isAlnum(c) || c == '_'; });
      const clang::SourceLocation at =
          sources.getLocForStartOfFile(file).getLocWithOffset(
              static_cast<int>(from));
      from += name.size();
      clang::Token token;
      // Not in a comment or a string, nor the end of a longer name.
      if (!seen.insert(name).second ||
          clang::Lexer::GetBeginningOfToken(at, sources,
                                            preprocessor.getLangOpts()) != at ||
          clang::Lexer::getRawToken(at, token, sources,
                                    preprocessor.getLangOpts()) ||
          token.isNot(clang::tok::raw_identifier) ||
          !isUnknown(preprocessor.getIdentifierInfo(name)))
        continue;
      const std::optional<clang::Token> next = after(at);
      if ((next &&
           next->isOneOf(clang::tok::raw_identifier, clang::tok::star)) ||
          synonymOf(name) != nullptr || !nearest(name).empty())
        found.push_back({.name = name.str(), .at = at});
    }
    return found;
  }

  void say(const Unknown &unknown, clang::DiagnosticsEngine::Level level) {
    clang::DiagnosticsEngine &diagnostics = preprocessor.getDiagnostics();
    diagnostics.Report(unknown.at,
                       diagnostics.getCustomDiagID(
                           level, "'%0' is not an annotation of <weavec.h> "
                                  "[weavec-safe:bad-annotation]"))
        << unknown.name;
    const unsigned note =
        diagnostics.getCustomDiagID(clang::DiagnosticsEngine::Note, "%0");
    if (const Synonym *means = synonymOf(unknown.name)) {
      diagnostics.Report(unknown.at, note) << means->text;
      return;
    }
    if (const std::string spelled = nearest(unknown.name); !spelled.empty())
      diagnostics.Report(unknown.at, note) << "did you mean '" + spelled + "'?";
    else
      diagnostics.Report(unknown.at, note)
          << "<weavec.h> says what each annotation means";
  }

  void report(const Unknown &unknown) {
    stopped = true;
    clang::DiagnosticsEngine &diagnostics = preprocessor.getDiagnostics();
    if (!preprocessor.isMacroDefined("WEAVEC_H")) {
      diagnostics.Report(unknown.at, diagnostics.getCustomDiagID(
                                         clang::DiagnosticsEngine::Fatal,
                                         "'%0' needs '#include <weavec.h>' "
                                         "[weavec-safe:bad-annotation]"))
          << unknown.name;
      return;
    }
    // Every name at once, and the last ends the compile: what the parser
    // makes of the rest says nothing about the program.
    const llvm::SmallVector<Unknown, 4> more = others(unknown);
    say(unknown, more.empty() ? clang::DiagnosticsEngine::Fatal
                              : clang::DiagnosticsEngine::Error);
    for (const Unknown &each : more)
      say(each, &each == &more.back() ? clang::DiagnosticsEngine::Fatal
                                      : clang::DiagnosticsEngine::Error);
  }

  clang::Preprocessor &preprocessor;
  clang::Token last{};
  clang::Token beforeLast{};
  bool stopped = false;
};

} // namespace

void watchAnnotations(const clang::CompilerInstance &compiler) {
  if (!compiler.hasPreprocessor())
    return;
  compiler.getPreprocessor().setTokenWatcher(
      [watch = AnnotationWatch(compiler.getPreprocessor())](
          const clang::Token &token) mutable { watch.read(token); });
}

} // namespace weavec::frontend

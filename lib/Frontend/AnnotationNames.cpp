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
    Synonym{"NONNULL", "",
            "write nothing: an access through a pointer that is null stops "
            "the program"},
    Synonym{"NOT_NULL", "",
            "write nothing: an access through a pointer that is null stops "
            "the program"},
    Synonym{"NULLABLE", "", "write nothing: any pointer may be null"},
    Synonym{"NOESCAPE", "",
            "write nothing: a function keeps a parameter only if it says "
            "'WEAVEC_ESCAPES'"},
    Synonym{"NO_ESCAPE", "",
            "write nothing: a function keeps a parameter only if it says "
            "'WEAVEC_ESCAPES'"},
    Synonym{"SINGLE", "",
            "write nothing: the bound of a pointer without an annotation is "
            "found when the program runs"},
    Synonym{"CSTR", "NULL_TERMINATED", "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{"CSTRING", "NULL_TERMINATED",
            "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{"STRING", "NULL_TERMINATED",
            "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{"NUL", "NULL_TERMINATED", "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{"TERMINATED", "NULL_TERMINATED",
            "a string is 'WEAVEC_NULL_TERMINATED'"},
    Synonym{"END", "ENDED_BY",
            "a pointer to an array's end bounds another with "
            "'WEAVEC_ENDED_BY(end)'"},
    Synonym{"BYTES", "SIZED_BY",
            "a number of bytes is 'WEAVEC_SIZED_BY(size)'"},
    Synonym{"SIZE", "SIZED_BY", "a number of bytes is 'WEAVEC_SIZED_BY(size)'"},
    Synonym{"SIZED", "SIZED_BY",
            "a number of bytes is 'WEAVEC_SIZED_BY(size)'"},
    Synonym{"COUNTED", "COUNTED_BY",
            "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{"COUNT", "COUNTED_BY",
            "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{"LEN", "COUNTED_BY",
            "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{"LENGTH", "COUNTED_BY",
            "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{"ARRAY", "COUNTED_BY",
            "a number of elements is 'WEAVEC_COUNTED_BY(count)'"},
    Synonym{"LIFETIME", "LIFETIMEBOUND",
            "a parameter that the result points into is "
            "'WEAVEC_LIFETIMEBOUND'"},
    Synonym{"BORROW", "BORROWED",
            "a member that points to what something else owns is "
            "'WEAVEC_BORROWED'"},
    Synonym{"BORROWS", "BORROWED",
            "a member that points to what something else owns is "
            "'WEAVEC_BORROWED'"},
    Synonym{"OWNER", "OWNED",
            "a pointer that releases its block is 'WEAVEC_OWNED'"},
    Synonym{"OWNS", "OWNED",
            "a pointer that releases its block is 'WEAVEC_OWNED'"},
    Synonym{"OWNERSHIP", "OWNED",
            "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{"TAKES", "OWNED",
            "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{"CONSUMES", "OWNED",
            "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{"CONSUMED", "OWNED",
            "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{"MOVED", "OWNED",
            "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{"MOVES", "OWNED",
            "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{"RELEASES", "OWNED",
            "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{"FREES", "OWNED",
            "a parameter whose block the function takes is 'WEAVEC_OWNED'"},
    Synonym{"ESCAPING", "ESCAPES",
            "a parameter that the function keeps is 'WEAVEC_ESCAPES'"},
    Synonym{"KEEPS", "ESCAPES",
            "a parameter that the function keeps is 'WEAVEC_ESCAPES'"},
    Synonym{"TRUSTED", "UNSAFE",
            "a function or a block that is not checked is 'WEAVEC_UNSAFE'"},
    Synonym{"UNCHECKED", "UNSAFE",
            "a function or a block that is not checked is 'WEAVEC_UNSAFE'"},
    Synonym{"GUARDED_BY", "LOCKED",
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
      report({token.getIdentifierInfo()->getName().str(), token.getLocation()});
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
        found.push_back({name.str(), at});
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

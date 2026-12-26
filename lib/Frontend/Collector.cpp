//===- Collector.cpp - A compile's diagnostics as data --------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Collector.h"

#include "clang/Basic/DiagnosticIDs.h"
#include "clang/Basic/FileEntry.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/xxhash.h"

#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace weavec::frontend {

static std::string absoluteName(clang::FileEntryRef entry) {
  const llvm::StringRef real = entry.getFileEntry().tryGetRealPathName();
  llvm::SmallString<256> name(real.empty() ? entry.getName() : real);
  std::ignore = llvm::sys::fs::make_absolute(name);
  llvm::sys::path::remove_dots(name, /*remove_dot_dot=*/true);
  return name.str().str();
}

std::string absolutePath(const clang::SourceManager &sources,
                         clang::SourceLocation at) {
  const clang::OptionalFileEntryRef entry = sources.getFileEntryRefForID(
      sources.getFileID(sources.getExpansionLoc(at)));
  return entry ? absoluteName(*entry) : std::string();
}

void listFiles(const clang::SourceManager &sources,
               std::vector<ReadFile> &project,
               std::vector<SystemFile> *system) {
  std::set<std::string> seen;
  for (unsigned i = 0; i < sources.local_sloc_entry_size(); ++i) {
    const clang::SrcMgr::SLocEntry &entry = sources.getLocalSLocEntry(i);
    if (!entry.isFile())
      continue;
    const bool user =
        entry.getFile().getFileCharacteristic() == clang::SrcMgr::C_User;
    if (!user && system == nullptr)
      continue;
    const clang::SrcMgr::ContentCache &content =
        entry.getFile().getContentCache();
    if (!content.OrigEntry)
      continue;
    const std::string path = absoluteName(*content.OrigEntry);
    if (path.empty() || !seen.insert(path).second)
      continue;
    if (!user) {
      llvm::sys::fs::file_status status;
      if (!llvm::sys::fs::status(path, status))
        system->push_back(
            {.path = path,
             .size = status.getSize(),
             .changed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            status.getLastModificationTime().time_since_epoch())
                            .count()});
      continue;
    }
    const clang::FileID file = sources.translateFile(*content.OrigEntry);
    bool invalid = file.isInvalid();
    const llvm::StringRef data =
        invalid ? llvm::StringRef() : sources.getBufferData(file, &invalid);
    if (!invalid)
      project.push_back({.path = path,
                         .size = data.size(),
                         .hash = llvm::utohexstr(llvm::xxh3_64bits(data))});
  }
}

/// Where a diagnostic is, as Clang prints it: in a macro's argument, where
/// the argument is written, else where the macro is used.
template <typename Place>
static void placeAt(const clang::Diagnostic &info, Place &place) {
  if (!info.hasSourceManager() || info.getLocation().isInvalid())
    return;
  const clang::SourceManager &sources = info.getSourceManager();
  const clang::SourceLocation at = sources.getFileLoc(info.getLocation());
  place.file = absolutePath(sources, at);
  place.line = sources.getSpellingLineNumber(at);
  place.column = sources.getSpellingColumnNumber(at);
}

static bool ofWord(char c) {
  return llvm::isAlnum(c) || c == '_';
}

/// RFC 0059 amendment 15: an annotation of weavec.h at the wrong side of
/// the name it is for. Clang's message names the attribute behind the macro
/// and not where it goes; this one says that, with the edit that moves it.
static bool sayPlace(const clang::Diagnostic &info, CompileDiagnostic &each) {
  if (!info.hasSourceManager() || !info.getLocation().isMacroID())
    return false;
  const bool type =
      llvm::StringRef(each.message).contains("clang::annotate_type");
  if (!type && !llvm::StringRef(each.message).contains("'lifetimebound'"))
    return false;
  const clang::SourceManager &sources = info.getSourceManager();
  const clang::CharSourceRange range =
      sources.getExpansionRange(info.getLocation());
  const auto [file, begin] = sources.getDecomposedLoc(range.getBegin());
  bool invalid = false;
  const llvm::StringRef text = sources.getBufferData(file, &invalid);
  if (invalid || !text.substr(begin).starts_with("WEAVEC_"))
    return false;
  const auto word = [&](std::size_t from) {
    return text.substr(from).take_while(ofWord);
  };
  const auto arguments = [&](std::size_t from) {
    // Past `(n)`, if it is there.
    if (!text.substr(from).starts_with("("))
      return from;
    const std::size_t close = text.find(')', from);
    return close == llvm::StringRef::npos ? from : close + 1;
  };
  const llvm::StringRef name = word(begin);
  const std::size_t end = arguments(begin + name.size());
  const std::string annotation = text.slice(begin, end).str();

  std::size_t to = begin;
  std::string insert;
  std::string declared;
  if (type) {
    // `struct json *j WEAVEC_DROPS`: back over the name (and what other
    // annotations follow it) to the `*`.
    while (to > 0 && (ofWord(text[to - 1]) || llvm::isSpace(text[to - 1]) ||
                      text[to - 1] == '(' || text[to - 1] == ')' ||
                      text[to - 1] == '[' || text[to - 1] == ']'))
      --to;
    if (to == 0 || text[to - 1] != '*')
      return false;
    const llvm::StringRef after = text.slice(to, begin).trim();
    if (after.empty())
      return false;
    insert = annotation + " ";
    declared = "*" + insert + after.str();
  } else {
    // `char *WEAVEC_LIFETIMEBOUND s`: on to the end of the name.
    to = end;
    while (true) {
      while (to < text.size() && llvm::isSpace(text[to]))
        ++to;
      const llvm::StringRef next = word(to);
      if (next.empty())
        return false;
      const bool more = next.starts_with("WEAVEC_") || next == "const" ||
                        next == "restrict" || next == "volatile";
      to = more ? arguments(to + next.size()) : to + next.size();
      if (!more) {
        insert = " " + annotation;
        declared = next.str() + insert;
        break;
      }
    }
  }
  each.message = name.str() +
                 (type ? " is a part of the pointer's type: it goes after the "
                         "'*', before the name"
                       : " is for the parameter: it goes after its name");
  each.edits.clear();
  const std::string path = absolutePath(sources, range.getBegin());
  // (With a space beside it.)
  std::size_t first = begin;
  std::size_t stop = end;
  if (type && first > 0 && text[first - 1] == ' ')
    --first;
  else if (!type && stop < text.size() && text[stop] == ' ')
    ++stop;
  each.edits.push_back({.file = path,
                        .offset = static_cast<unsigned>(first),
                        .text = "",
                        .removed = text.slice(first, stop).str()});
  each.edits.push_back({.file = path,
                        .offset = static_cast<unsigned>(to),
                        .text = insert,
                        .removed = ""});
  RuleNote note;
  note.file = each.file;
  note.line = each.line;
  note.column = each.column;
  note.message = "write '" + declared + "'";
  each.notes.push_back(std::move(note));
  return true;
}

/// A line that uses an annotation in a file that sees no weavec.h.
static void sayInclude(const clang::Diagnostic &info, CompileDiagnostic &each) {
  if (!info.hasSourceManager() || info.getLocation().isInvalid())
    return;
  const clang::SourceManager &sources = info.getSourceManager();
  const auto [file, offset] =
      sources.getDecomposedLoc(sources.getFileLoc(info.getLocation()));
  bool invalid = false;
  const llvm::StringRef text = sources.getBufferData(file, &invalid);
  if (invalid)
    return;
  const std::size_t line = text.rfind('\n', offset) + 1;
  if (!text.substr(line)
           .take_until([](char c) { return c == '\n'; })
           .contains("WEAVEC_"))
    return;
  for (unsigned i = 0; i < sources.local_sloc_entry_size(); ++i) {
    const clang::SrcMgr::SLocEntry &entry = sources.getLocalSLocEntry(i);
    if (entry.isFile() && entry.getFile().getContentCache().OrigEntry &&
        llvm::sys::path::filename(
            entry.getFile().getContentCache().OrigEntry->getName()) ==
            "weavec.h")
      return;
  }
  RuleNote note;
  note.file = each.file;
  note.line = each.line;
  note.column = each.column;
  note.message = "the WEAVEC_ annotations are in <weavec.h>: add '#include "
                 "<weavec.h>'";
  each.notes.push_back(std::move(note));
}

void DiagnosticCollector::HandleDiagnostic(
    clang::DiagnosticsEngine::Level level, const clang::Diagnostic &info) {
  DiagnosticConsumer::HandleDiagnostic(level, info);
  if (level < clang::DiagnosticsEngine::Note)
    return;
  llvm::SmallString<256> message;
  info.FormatDiagnostic(message);
  if (level == clang::DiagnosticsEngine::Note) {
    if (collected.empty())
      return;
    RuleNote note;
    placeAt(info, note);
    note.message = message.str().str();
    collected.back().notes.push_back(std::move(note));
    return;
  }
  // (A remark's notes are not the last error's.)
  CompileDiagnostic each;
  if (level == clang::DiagnosticsEngine::Remark)
    each.level = "remark";
  else if (level == clang::DiagnosticsEngine::Warning)
    each.level = "warning";
  else
    each.level = "error";
  each.option = info.getDiags()
                    ->getDiagnosticIDs()
                    ->getWarningOptionForDiag(info.getID())
                    .str();
  placeAt(info, each);
  each.message = message.str().str();
  for (const clang::FixItHint &hint : info.getFixItHints()) {
    if (!info.hasSourceManager())
      break;
    const clang::SourceManager &sources = info.getSourceManager();
    const clang::SourceLocation begin = hint.RemoveRange.getBegin();
    // (A hint that moves text, or that is in a macro, is Clang's to print.)
    if (begin.isInvalid() || begin.isMacroID() ||
        hint.InsertFromRange.isValid() || !hint.RemoveRange.isCharRange()) {
      each.edits.clear();
      break;
    }
    const auto [file, offset] = sources.getDecomposedLoc(begin);
    const auto [endFile, end] =
        sources.getDecomposedLoc(hint.RemoveRange.getEnd());
    bool invalid = file != endFile || end < offset;
    const llvm::StringRef data = sources.getBufferData(file, &invalid);
    if (invalid || end > data.size())
      break;
    each.edits.push_back({.file = absolutePath(sources, begin),
                          .offset = offset,
                          .text = hint.CodeToInsert,
                          .removed = data.slice(offset, end).str()});
  }
  if (level >= clang::DiagnosticsEngine::Error && !sayPlace(info, each))
    sayInclude(info, each);
  collected.push_back(std::move(each));
}

std::vector<CompileDiagnostic>
DiagnosticCollector::settle(std::vector<RuleError> &errors) {
  std::vector<CompileDiagnostic> rest;
  for (CompileDiagnostic &each : collected) {
    if (each.level == "remark")
      continue;
    llvm::StringRef text = each.message;
    const std::size_t tag = text.rfind(" [weavec-safe:");
    if (tag == llvm::StringRef::npos) {
      rest.push_back(std::move(each));
      continue;
    }
    const llvm::StringRef said = text.take_front(tag);
    const auto error = llvm::find_if(errors, [&](const RuleError &other) {
      return other.message == said && other.line == each.line &&
             other.column == each.column && other.file == each.file &&
             other.notes.empty() && !other.surveyed;
    });
    if (error != errors.end())
      error->notes = std::move(each.notes);
    else
      rest.push_back(std::move(each));
  }
  collected.clear();
  return rest;
}

} // namespace weavec::frontend

//===- Fixer.cpp - weavec fix ---------------------------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0049 §6. The fixer reads the ledgers a survey wrote, merges the fixes
// their errors carry by declaration, writes the certain ones and the likely
// ones that agree, and runs the rules again (each unit's recorded command,
// with -fsyntax-only) on the units an edit reached. A likely fix that
// brings an error with no fix is taken out again and not proposed again. It
// stops when a round applies nothing, and marks the files left with no
// error WEAVEC_SAFE_FILE. Nothing it writes is believed: the rules check an
// annotation the fixer wrote as one a person did.
//
//===----------------------------------------------------------------------===//

#include "weavec/Config/Version.h"
#include "weavec/Frontend/Command.h"
#include "weavec/Frontend/EnforcementLedger.h"
#include "weavec/Frontend/Project.h"
#include "weavec/Frontend/RuleFix.h"
#include "weavec/Frontend/SafeCheck.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/xxhash.h"

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace weavec::frontend {

namespace {

/// An insertion the fixer made, kept so that it can be taken out; RFC 0051
/// §4.1: with the text it removed there first, put back when it is.
struct Inserted {
  unsigned offset = 0;
  std::string text;
  std::string key;
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string removed = {};
  /// It is what follows a later insertion in the middle of an earlier one.
  bool rest = false;
};

/// The fixer's state and options.
struct Fixer {
  std::string executable;
  bool dryRun = false;
  bool certainOnly = false;
  bool mark = true;
  /// RFC 0056 §8: `--bounds`: what is written is what the
  /// units' lists of found bounds propose, not the errors' fixes.
  bool bounds = false;
  std::vector<std::string> only;
  unsigned rounds = 16;
  unsigned jobs = 1;
  std::string work;
  /// The units, by directory and source.
  std::map<std::string, LedgerUnit> units;
  /// The files' current text, and what the fixer inserted in each.
  std::map<std::string, std::string> texts;
  std::map<std::string, std::vector<Inserted>> inserted;
  /// The fixes written, by declaration and aspect: their level, and what
  /// they stated; those taken out, and why.
  std::map<std::string, RuleFix> applied;
  std::map<std::string, std::string> withdrawn;
  llvm::json::Array log;
  std::vector<std::string> marked;
  unsigned run = 0;
  /// The first error of the last run that is not a rule's.
  std::string broken;
  /// The first error of each compile that fails so.
  std::vector<std::string> failures;
  /// Of the first run: how many compiles failed so, and what each said. Their
  /// units are not read.
  std::vector<std::string> unread;
  /// The messages of the first run's warnings that are errors.
  std::set<std::string> warned;

  //===--------------------------------------------------------------------===//
  // Ledgers
  //===--------------------------------------------------------------------===//

  bool read(const std::string &path) {
    std::vector<LedgerUnit> list;
    std::string error;
    if (!readLedger(path, list, error)) {
      llvm::errs() << "weavec: fix: " << error << '\n';
      return false;
    }
    for (LedgerUnit &unit : list) {
      if (unit.command.empty()) {
        llvm::errs() << "weavec: fix: '" << path
                     << "' records no command; it was not written under "
                        "-fweavec-safe-survey\n";
        return false;
      }
      std::string key =
          unit.directory + "\n" + absoluteFrom(unit.source, unit.directory);
      for (const std::string &flag : flagsOf(unit))
        key += "\n" + flag;
      units[std::move(key)] = std::move(unit);
    }
    return true;
  }

  //===--------------------------------------------------------------------===//
  // Running the rules again
  //===--------------------------------------------------------------------===//

  /// The flags of a unit's command (the compiler's name first), its source
  /// among them, without the command's other sources and what a survey adds.
  static std::vector<std::string> flagsOf(const LedgerUnit &unit) {
    std::vector<std::string> flags =
        withoutOutputs(llvm::ArrayRef(unit.command).drop_front());
    const std::string source = absoluteFrom(unit.source, unit.directory);
    llvm::erase_if(flags, [&](llvm::StringRef flag) {
      return flag == "-fweavec-safe-survey" || flag == "-fno-weavec-summary" ||
             flag == "-ferror-limit=0" || flag.starts_with("--driver-mode=") ||
             (!flag.starts_with("-") && isSource(flag) &&
              absoluteFrom(flag, unit.directory) != source);
    });
    return flags;
  }

  /// A unit to survey: its directory, its flags with its source, and
  /// whether it is the C++ driver's.
  using Survey = std::tuple<std::string, std::vector<std::string>, bool>;

  /// Surveys each unit, `jobs` at a time; their ledgers replace the units'.
  bool runAll(const std::set<Survey> &surveys, const std::string &wants) {
    // Emptied first: an earlier fixer run's ledgers are not this one's.
    const std::string dir = work + "/run-" + std::to_string(++run) + "/";
    std::ignore = llvm::sys::fs::remove_directories(dir);
    std::ignore = llvm::sys::fs::create_directories(dir);
    std::vector<CompilerRun> runs;
    for (const auto &[directory, flags, cxx] : surveys) {
      const std::string name = dir + std::to_string(runs.size());
      CompilerRun each{
          .directory = directory, .arguments = {}, .log = name + ".log"};
      if (cxx)
        each.arguments.emplace_back("--driver-mode=g++");
      llvm::append_range(each.arguments, flags);
      llvm::append_range(each.arguments,
                         std::array<std::string, 5>{
                             "-fsyntax-only", "-ferror-limit=0",
                             "-fweavec-safe-survey", "-fno-weavec-summary",
                             "-fweavec-ledger=" + name + ".ledger.json"});
      if (!wants.empty())
        each.arguments.push_back("-fweavec-fix-wants=" + wants);
      runs.push_back(std::move(each));
    }
    std::string error;
    bool ok = runCompilers(executable, runs, jobs, error);
    if (!ok)
      llvm::errs() << "weavec: fix: the rules could not be run: " << error
                   << '\n';
    // A compile that fails other than by a rule: an edit broke it.
    broken.clear();
    failures.clear();
    // (A warning that is an error, of Clang's or of the program's flags: the
    // rules ran, and it stops the fixer only if it is new.)
    const bool first = wants.empty();
    if (first)
      unread.clear();
    std::set<std::string> skipped;
    for (const CompilerRun &each : runs) {
      std::string failed;
      if (auto printed = llvm::MemoryBuffer::getFile(each.log))
        for (llvm::StringRef line : llvm::split((*printed)->getBuffer(), '\n'))
          if (failed.empty() && isError(line) &&
              (!line.contains("[weavec-safe:") || saysPlace(line))) {
            const std::string message =
                line.substr(line.find(" error: ")).str();
            if (first && line.contains(" [-Werror,-W"))
              warned.insert(message);
            else if (!warned.contains(message))
              failed = line.str();
          }
      if (!failed.empty())
        failures.push_back(failed);
      if (failed.empty())
        continue;
      if (broken.empty())
        broken = failed;
      if (first) {
        unread.push_back(std::move(failed));
        skipped.insert(llvm::sys::path::stem(each.log).str() + ".ledger.json");
      }
    }
    std::vector<std::string> paths;
    ledgersOf(dir, paths);
    for (const std::string &path : paths)
      if (!skipped.contains(llvm::sys::path::filename(path).str()))
        ok = read(path) && ok;
    return ok;
  }

  /// The fixes of `fixes` that are written on the lines where compiles fail
  /// (`src/parse.c:12:7: error: …`).
  std::set<std::string>
  writtenWhereBroken(const std::map<std::string, RuleFix> &fixes) const {
    std::set<std::string> found;
    for (const std::string &failure : failures) {
      const llvm::StringRef place =
          llvm::StringRef(failure).split(" error: ").first.rtrim(": ");
      const auto [before, column] = place.rsplit(':');
      const auto [file, number] = before.rsplit(':');
      unsigned line = 0;
      if (number.getAsInteger(10, line) || line == 0)
        continue;
      const llvm::StringRef name = llvm::sys::path::filename(file);
      for (const auto &[path, record] : inserted) {
        if (llvm::sys::path::filename(path) != name)
          continue;
        const auto text = texts.find(path);
        if (text == texts.end())
          continue;
        std::size_t begin = 0;
        for (unsigned each = 1; each < line && begin != std::string::npos;
             ++each) {
          begin = text->second.find('\n', begin);
          begin += begin == std::string::npos ? 0 : 1;
        }
        const std::size_t end =
            begin == std::string::npos ? begin : text->second.find('\n', begin);
        for (const Inserted &each : record)
          if (begin != std::string::npos && each.offset <= end &&
              each.offset + each.text.size() >= begin &&
              fixes.contains(each.key))
            found.insert(each.key);
      }
    }
    return found;
  }

  /// The edits whose text is at `line` and `column` of `path`.
  std::set<std::string> writtenAt(const std::string &path, unsigned line,
                                  unsigned column) const {
    std::set<std::string> found;
    const auto text = texts.find(path);
    const auto record = inserted.find(path);
    if (text == texts.end() || record == inserted.end() || line == 0 ||
        column == 0)
      return found;
    std::size_t at = 0;
    for (unsigned each = 1; each < line; ++each) {
      at = text->second.find('\n', at);
      if (at == std::string::npos)
        return found;
      ++at;
    }
    at += column - 1;
    for (const Inserted &each : record->second)
      if (each.offset <= at && at < each.offset + each.text.size())
        found.insert(each.key);
    return found;
  }

  /// Whether `line` of what a compile printed says an error, and is not a line
  /// of the source that it quotes (`    7 |   log("read error: %s");`).
  static bool isError(llvm::StringRef line) {
    const std::size_t at = line.find(" error: ");
    return at != llvm::StringRef::npos && !line.take_front(at).contains(" | ");
  }

  /// RFC 0061 amendment 8: moves the annotations that `surveys` has at the
  /// wrong side of a name (`struct json *j WEAVEC_DROPS`), which Clang rejects,
  /// where `weavec check` says they go; how many.
  std::size_t placeAnnotations(const std::set<Survey> &surveys) {
    const std::string dir = work + "/place/";
    std::ignore = llvm::sys::fs::remove_directories(dir);
    std::ignore = llvm::sys::fs::create_directories(dir);
    std::vector<CompilerRun> runs;
    for (const auto &[directory, flags, cxx] : surveys) {
      const std::string name = dir + std::to_string(runs.size());
      CompilerRun each{
          .directory = directory, .arguments = {}, .log = name + ".log"};
      if (cxx)
        each.arguments.emplace_back("--driver-mode=g++");
      llvm::append_range(each.arguments, flags);
      llvm::append_range(each.arguments,
                         std::array<std::string, 5>{
                             "-fsyntax-only", "-ferror-limit=0",
                             "-fweavec-check", "-fno-weavec-summary",
                             "-fweavec-ledger=" + name + ".ledger.json"});
      runs.push_back(std::move(each));
    }
    std::string error;
    std::ignore = runCompilers(executable, runs, jobs, error);
    std::vector<std::string> paths;
    ledgersOf(dir, paths);
    std::map<std::string, std::vector<std::pair<unsigned, Inserted>>> edits;
    std::set<std::tuple<std::string, unsigned, std::string>> seen;
    std::size_t moved = 0;
    for (const std::string &path : paths) {
      std::vector<LedgerUnit> list;
      if (!readLedger(path, list, error))
        continue;
      for (const LedgerUnit &unit : list)
        for (const CompileDiagnostic &each : unit.diagnostics) {
          // (Of all that Clang proposes, only this is no guess.)
          if (each.edits.size() != 2 ||
              !llvm::StringRef(each.edits.front().removed)
                   .trim()
                   .starts_with("WEAVEC_") ||
              !llvm::all_of(each.edits,
                            [&](const FixEdit &edit) {
                              return allowed(edit.file) && load(edit.file);
                            }) ||
              !seen.emplace(each.file, each.line, each.message).second)
            continue;
          ++moved;
          for (const FixEdit &edit : each.edits)
            edits[edit.file].emplace_back(edit.offset,
                                          Inserted{.offset = 0,
                                                   .text = edit.text,
                                                   .key = "place@",
                                                   .removed = edit.removed});
        }
    }
    std::set<std::string> changed;
    for (auto &[file, list] : edits) {
      insert(file, std::move(list));
      changed.insert(file);
    }
    return save(changed) ? moved : 0;
  }

  /// The units that read one of `changed`, run again.
  bool rerun(const std::set<std::string> &changed) {
    std::set<Survey> surveys;
    for (const auto &[key, unit] : units)
      if (llvm::any_of(unit.files, [&](const ReadFile &file) {
            return changed.contains(file.path);
          }))
        surveys.emplace(unit.directory, flagsOf(unit), unit.cxx);
    return surveys.empty() || runAll(surveys, wantsFile());
  }

  /// §5: the declarations whose bound an error wants, for every unit to
  /// say what it sees of them.
  std::string wantsFile() const {
    std::set<std::string> wanted;
    for (const auto &[key, unit] : units) {
      for (const RuleError &error : unit.errors)
        for (const RuleFix &fix : error.fixes)
          if (fix.aspect == "bound")
            wanted.insert(fix.declaration);
      // RFC 0056 §8: and those whose bound is found.
      if (bounds)
        for (const FoundBound &found : unit.found)
          if (!found.declaration.empty())
            wanted.insert(found.declaration);
    }
    const std::string path = work + "/wants.txt";
    std::error_code ec;
    llvm::raw_fd_ostream out(path, ec);
    for (const std::string &each : wanted)
      out << each << '\n';
    return path;
  }

  //===--------------------------------------------------------------------===//
  // Merging and applying
  //===--------------------------------------------------------------------===//

  /// A fix's key: its declaration and what it states of it; an agreement
  /// (C2) by what it writes too, since one base agrees with each override.
  static std::string keyOf(const RuleFix &fix) {
    return fix.declaration + "|" + fix.aspect +
           (fix.aspect == "copy" ? "|" + fix.fact : "");
  }

  bool allowed(const std::string &file) const {
    if (only.empty())
      return true;
    return llvm::any_of(only, [&](const std::string &prefix) {
      return llvm::StringRef(file).starts_with(prefix);
    });
  }

  /// RFC 0061 amendment 20: whether the other units show what the choice
  /// `fix` rests on. (Without their ledgers, it is a choice.)
  /// `late`: nothing else is left to write, so that what a function was found
  /// to need is on its declaration, and that it asks for nothing is a fact
  /// (amendment 22).
  bool shown(const RuleFix &fix, bool late) const {
    return !fix.rests.empty() &&
           llvm::all_of(fix.rests, [&](const std::string &fact) {
             const llvm::StringRef text = fact;
             // (What rests on that no file does otherwise: one that does not
             // compile may.)
             if (!unread.empty() &&
                 (text.starts_with("zeroed ") || text.starts_with("leaves ") ||
                  text.starts_with("releases ") || text.starts_with("set ")))
               return false;
             // (A result that no caller only looks at: amendment 86.)
             if (text.starts_with("handed "))
               return !says("looked " + text.substr(7).str());
             // (Objects that no file leaves with other bytes.)
             if (text.starts_with("zeroed ") &&
                 says("raw " + text.substr(7).str()))
               return false;
             // (A member that every function which makes such an object sets.)
             if (llvm::StringRef member = text; member.consume_front("set "))
               return !says("unset " + member.str());
             // RFC 0063 §5: what the callers of a function that takes a block
             // only if it succeeds do where it fails.
             if (llvm::StringRef parameter = text;
                 parameter.consume_front("leaves "))
               return leftToCallers(parameter.str());
             if (llvm::StringRef parameter = text;
                 parameter.consume_front("releases "))
               return !leftToCallers(parameter.str());
             if (text.starts_with("given "))
               return allGiven(fact);
             return (late || !text.starts_with("checked ")) &&
                    !unitOf(fact).empty();
           });
  }
  /// Amendment 90: whether each function that is given to the pointers of
  /// `fact` is known to do what the fix says of them, and one is given.
  bool allGiven(const std::string &fact) const {
    std::set<std::string> seen = {fact};
    std::vector<std::string> open = {fact};
    bool any = false;
    while (!open.empty()) {
      const std::string from = std::move(open.back());
      open.pop_back();
      for (const auto &[key, unit] : units)
        for (const RuleFix &each : unit.evidence) {
          llvm::StringRef rest = each.fact;
          if (each.level != "fact" || !rest.consume_front(from + " "))
            continue;
          if (!rest.starts_with("given ")) {
            if (unitOf(rest.str()).empty())
              return false;
            any = true;
          } else if (seen.insert(rest.str()).second) {
            open.push_back(rest.str());
          }
        }
    }
    return any;
  }
  /// Amendment 69: whether `fix` takes out nothing but what the fixer wrote: a
  /// release, where a function was then found to release the block too. (A
  /// statement of the program's own stays: what took the block may only read
  /// it.)
  bool takesOwn(const RuleFix &fix) const {
    return fix.aspect == "removal" && !fix.edits.empty() &&
           llvm::all_of(fix.edits, [&](const FixEdit &edit) {
             const llvm::StringRef gone = llvm::StringRef(edit.removed).trim();
             const auto record = inserted.find(edit.file);
             if (gone.empty() || !edit.text.empty() || record == inserted.end())
               return false;
             const std::size_t begin = edit.offset + edit.removed.find(gone);
             return llvm::any_of(record->second, [&](const Inserted &each) {
               return each.offset <= begin &&
                      begin + gone.size() <= each.offset + each.text.size();
             });
           });
  }
  /// Whether a caller releases the block of `parameter` after the call, or none
  /// forgets it.
  bool leftToCallers(const std::string &parameter) const {
    return !unitOf("left " + parameter).empty() ||
           unitOf("forgotten " + parameter).empty();
  }
  /// Amendment 72: whether a unit reports `fact`, or `fact unless f` where none
  /// says that the allocator `f` clears what it returns.
  bool says(const std::string &fact) const {
    return llvm::any_of(units, [&](const auto &each) {
      return llvm::any_of(each.second.evidence, [&](const RuleFix &one) {
        llvm::StringRef text = one.fact;
        return one.level == "fact" && text.consume_front(fact) &&
               (text.empty() || (text.consume_front(" unless ") &&
                                 unitOf("clears " + text.str()).empty()));
      });
    });
  }
  /// The source of a unit that reports `fact`; empty if none does.
  std::string unitOf(const std::string &fact) const {
    for (const auto &[key, unit] : units)
      for (const RuleFix &each : unit.evidence)
        if (each.level == "fact" && each.fact == fact)
          return unit.source;
    return "";
  }
  /// What says so, for the log.
  std::string sourceOf(const RuleFix &fix) const {
    std::set<std::string> sources;
    for (const std::string &fact : fix.rests)
      if (const std::string source = unitOf(fact); !source.empty())
        sources.insert(source);
    if (sources.empty())
      return "as the calls of the function show";
    return "as " + llvm::join(sources, ", ") + " shows";
  }

  /// Whether `edit` writes a `WEAVEC_WHEN` where `into` does, which then has
  /// the values of both: each file reads the member under its own.
  static bool joinsWhen(FixEdit &into, const FixEdit &edit) {
    const llvm::StringRef macro = " WEAVEC_WHEN(";
    llvm::StringRef added = edit.text;
    if (!llvm::StringRef(into.text).starts_with(macro) ||
        !added.consume_front(macro) || !added.consume_back(")"))
      return false;
    llvm::SmallVector<llvm::StringRef, 4> values;
    added.split(values, ", ");
    const std::string now = into.text;
    llvm::SmallVector<llvm::StringRef, 4> have;
    llvm::StringRef(now).drop_front(macro.size()).drop_back().split(have, ", ");
    into.text.pop_back();
    for (const llvm::StringRef value : values)
      if (!llvm::is_contained(have, value))
        into.text += ", " + value.str();
    into.text += ')';
    return true;
  }

  /// §3.2: what the units say of each declaration, merged: one fix to
  /// write, or a choice.
  std::map<std::string, RuleFix>
  merge(std::map<std::string, std::string> &choices, bool late = false) {
    std::map<std::string, std::vector<const RuleFix *>> proposed;
    const auto propose = [&](const std::vector<RuleFix> &fixes) {
      for (const RuleFix &fix : fixes) {
        // (RFC 0063 §5: of two ways, the one that the callers show.)
        if (fix.aspect == "if" && fix.level == "choice" && !shown(fix, late))
          continue;
        // (Amendment 72: nor one that rests on what some file denies.)
        if (fix.level != "choice" && !fix.rests.empty() && !shown(fix, late))
          continue;
        // (RFC 0061 amendment 49: a member that another file steps.)
        if (fix.aspect == "owned" &&
            (!unitOf("stepped " + fix.declaration).empty() ||
             // (Amendment 55: or that the function that releases such a struct
             // leaves alone.)
             !unitOf("spared " + fix.declaration).empty()))
          continue;
        if ((fix.level != "choice" || shown(fix, late) || takesOwn(fix)) &&
            !withdrawn.contains(keyOf(fix)) && !applied.contains(keyOf(fix)) &&
            (!certainOnly || fix.level == "certain"))
          proposed[keyOf(fix)].push_back(&fix);
        // The others are other ways, but for owners (RFC 0061 §2): a block
        // that comes from several places needs each of them.
        if (!llvm::StringRef(fix.aspect).starts_with("owned"))
          break;
      }
    };
    // Where a unit shows that a member is a view's, which another unit that
    // reads the same header may not see.
    std::set<std::tuple<std::string, unsigned, unsigned>> views;
    for (const auto &[key, unit] : units)
      for (const RuleError &error : unit.errors)
        if (!error.fixes.empty() && error.fixes.front().aspect == "borrowed" &&
            !withdrawn.contains(keyOf(error.fixes.front())))
          views.emplace(error.file, error.line, error.column);
    for (const auto &[key, unit] : units) {
      // RFC 0056 §8: a found bound is no error, and `weavec fix` writes
      // none; `weavec fix --bounds` writes those and nothing else.
      if (bounds) {
        for (const FoundBound &found : unit.found)
          propose(found.fixes);
        continue;
      }
      for (const RuleError &error : unit.errors)
        if (error.fixes.empty() || error.fixes.front().aspect == "borrowed" ||
            !views.contains({error.file, error.line, error.column}))
          propose(error.fixes);
    }
    // RFC 0043 amendment 184: what a unit shows never to return, if the rules
    // have something to say of owners in another.
    const auto asked = [](const LedgerUnit &unit) {
      return llvm::any_of(unit.errors, [](const RuleError &error) {
        return llvm::StringRef(error.rule).starts_with("owner-");
      });
    };
    for (const auto &[key, unit] : units) {
      const std::string &source = unit.source;
      if (!bounds && llvm::any_of(units, [&](const auto &other) {
            return other.second.source != source && asked(other.second);
          }))
        for (const RuleFix &fix : unit.evidence)
          if (fix.aspect == "noreturn" && !withdrawn.contains(keyOf(fix)) &&
              !applied.contains(keyOf(fix)))
            proposed[keyOf(fix)].push_back(&fix);
    }
    // RFC 0068 amendment 10: the objects of a collected heap refer to each
    // other, and what its other pointers are to say is known once that is
    // said: this goes first, alone.
    if (!bounds && !certainOnly && llvm::any_of(units, [](const auto &unit) {
          return !unit.second.errors.empty();
        })) {
      std::map<std::string, std::vector<const RuleFix *>> collected;
      for (const auto &[key, unit] : units)
        for (const RuleFix &fix : unit.evidence)
          if (fix.aspect == "aliased" && fix.level == "likely" &&
              !withdrawn.contains(keyOf(fix)) && !applied.contains(keyOf(fix)))
            collected[keyOf(fix)].push_back(&fix);
      if (!collected.empty())
        proposed = std::move(collected);
    }
    // Every unit's evidence, once every proposal is known (§5).
    for (const auto &[key, unit] : units)
      for (const RuleFix &fix : unit.evidence)
        if (const auto found = proposed.find(keyOf(fix));
            found != proposed.end())
          found->second.push_back(&fix);
    std::map<std::string, RuleFix> merged;
    // RFC 0064 §5: what a pointer to a struct that counts its owners is to
    // say is known once the count is.
    const auto count = [](const auto &each) {
      return llvm::StringRef(each.first).ends_with("|refcount");
    };
    if (llvm::any_of(proposed, count))
      std::erase_if(proposed, [&](const auto &each) { return !count(each); });
    for (auto &[key, fixes] : proposed) {
      // An owner is taken over: that it is kept, or that a result is borrowed
      // from it, says less.
      if (const auto [declaration, aspect] = llvm::StringRef(key).rsplit('|');
          (aspect == "escapes" || aspect == "lifetimebound") &&
          proposed.contains(declaration.str() + "|owned"))
        continue;
      // (What escapes may be kept anywhere.)
      if (const auto [declaration, aspect] = llvm::StringRef(key).rsplit('|');
          aspect.starts_with("kept_by") &&
          proposed.contains(declaration.str() + "|escapes" +
                            aspect.substr(aspect.find('#')).str()))
        continue;
      std::map<std::string, const RuleFix *> facts;
      for (const RuleFix *fix : fixes)
        facts.emplace(fix->fact, fix);
      // The values that each file reads one member of a union under; each
      // place that a parameter is kept in, and what is to be said of each block
      // before one statement, one in a round.
      const auto allAre = [&](llvm::StringRef kind) {
        return llvm::all_of(facts, [&](const auto &fact) {
          return llvm::StringRef(fact.first).starts_with(kind);
        });
      };
      const auto ofBlock = [](const auto &fact) {
        const llvm::StringRef said = fact.first;
        return said.starts_with("released ") ||
               (said.starts_with("if (") && said.ends_with(" abort();"));
      };
      if (facts.size() > 1 && (allAre("when(") || allAre("kept_by(") ||
                               llvm::all_of(facts, ofBlock))) {
        const std::string first = facts.begin()->first;
        std::erase_if(facts,
                      [&](const auto &each) { return each.first != first; });
      }
      // (RFC 0063 amendment 13: callers that test a result in two ways, `< 0`
      // and `== 0`: what holds for the one that asks for the most, does for
      // all.)
      if (facts.size() > 1 && (allAre("owned_if(") || allAre("filled_if("))) {
        const auto asksAll = [&](const auto &each) {
          return llvm::all_of(facts, [&](const auto &other) {
            return llvm::all_of(
                other.second->rests, [&](const std::string &fact) {
                  return llvm::is_contained(each.second->rests, fact);
                });
          });
        };
        if (const auto most = llvm::find_if(facts, asksAll);
            most != facts.end()) {
          const std::string strictest = most->first;
          std::erase_if(
              facts, [&](const auto &each) { return each.first != strictest; });
        }
      }
      // A string that may be null is one that is.
      if (facts.contains("null_terminated") &&
          facts.contains("null_terminated_or_null"))
        facts.erase("null_terminated");
      // Two facts, certain ones too, are a choice.
      if (facts.size() != 1) {
        std::string text;
        for (const auto &[fact, fix] : facts)
          text += (text.empty() ? "" : ", or ") + fact;
        choices[key] = "'" + facts.begin()->second->name + "': " + text;
        continue;
      }
      // The edits of every unit (a header's declaration and a source's),
      // once each, with an include if any unit needs one there.
      RuleFix fix = *facts.begin()->second;
      if (fix.level == "choice") {
        fix.level = "likely";
        fix.evidence = sourceOf(fix);
      }
      for (const RuleFix *each : fixes)
        for (const FixEdit &edit : each->edits) {
          if (each->fact != fix.fact &&
              !llvm::StringRef(each->fact).starts_with("when("))
            break;
          auto have = llvm::find_if(fix.edits, [&](FixEdit &other) {
            return other.file == edit.file && other.offset == edit.offset &&
                   other.removed == edit.removed &&
                   (other.text == edit.text || joinsWhen(other, edit));
          });
          if (have == fix.edits.end())
            fix.edits.push_back(edit);
          else
            have->needsInclude = have->needsInclude || edit.needsInclude;
        }
      everywhere(fix);
      if (!fix.edits.empty() &&
          llvm::all_of(fix.edits,
                       [&](const FixEdit &edit) { return allowed(edit.file); }))
        merged.emplace(key, std::move(fix));
    }
    // (Amendment 106: a release that is taken out because a call takes the
    // block, if the call is to say with which results it does.)
    std::erase_if(merged, [&](const auto &each) {
      return each.second.aspect == "removal" &&
             llvm::any_of(each.second.because, [&](const std::string &taker) {
               return merged.contains(taker + "|if");
             });
    });
    return merged;
  }

  /// RFC 0061 §2: `fix` of a function or a global, on the declarations of it
  /// that other units have in files of their own.
  void everywhere(RuleFix &fix) {
    const llvm::StringRef fact = fix.fact;
    if (fact.starts_with("owned_if(") || fact.starts_with("filled_if(")) {
      addCondition(fix, fact.starts_with("owned_if(") ? "place" : "place*");
      return;
    }
    const llvm::StringRef kind = fact.rtrim('*');
    if (fix.edits.empty() || !fix.declaration.starts_with('|') ||
        (kind != "owned" && kind != "escapes" && kind != "drops" &&
         kind != "preserves" && kind != "locked" && kind != "unshared"))
      return;
    const std::string macro = "WEAVEC_" + kind.upper();
    const std::string place = "place" + fact.drop_front(kind.size()).str();
    for (const auto &[key, unit] : units)
      for (const RuleFix &each : unit.evidence) {
        if (each.aspect != place || each.declaration != fix.declaration)
          continue;
        for (FixEdit edit : each.edits) {
          if (!load(edit.file) || edit.offset > texts[edit.file].size())
            continue;
          llvm::StringRef there =
              llvm::StringRef(texts[edit.file]).drop_front(edit.offset);
          const bool space = there.consume_front(" ");
          if (there.starts_with(macro) ||
              llvm::any_of(fix.edits, [&](const FixEdit &other) {
                return other.file == edit.file && other.offset == edit.offset;
              }))
            continue;
          edit.text.replace(edit.text.find('@'), 1, macro);
          if (kind == "owned" && there.starts_with("WEAVEC_ESCAPES")) {
            edit.removed = space ? " WEAVEC_ESCAPES" : "WEAVEC_ESCAPES";
            edit.text = (space ? " " : "") + macro;
          } else if (kind == "escapes" && fix.aspect != "kept" &&
                     there.starts_with("WEAVEC_OWNED")) {
            continue;
          }
          fix.edits.push_back(std::move(edit));
        }
      }
  }

  /// RFC 0063 amendment 12: `_IF(return == 0)`, after the `WEAVEC_OWNED` of
  /// each other declaration, which `places` names.
  void addCondition(RuleFix &fix, llvm::StringRef places) {
    constexpr llvm::StringLiteral Owned = "WEAVEC_OWNED";
    if (fix.edits.empty() || !fix.declaration.starts_with('|') ||
        !llvm::StringRef(fix.edits.front().text).starts_with("_IF("))
      return;
    const std::string condition = fix.edits.front().text;
    for (const auto &[key, unit] : units)
      for (const RuleFix &each : unit.evidence) {
        if (each.aspect != places || each.declaration != fix.declaration)
          continue;
        for (FixEdit edit : each.edits) {
          if (!load(edit.file) || edit.offset > texts[edit.file].size())
            continue;
          llvm::StringRef there =
              llvm::StringRef(texts[edit.file]).drop_front(edit.offset);
          edit.offset += static_cast<unsigned>(there.consume_front(" "));
          if (!there.consume_front(Owned) ||
              there.starts_with(condition.substr(0, 4)))
            continue;
          edit.offset += Owned.size();
          edit.text = condition;
          if (llvm::none_of(fix.edits, [&](const FixEdit &other) {
                return other.file == edit.file && other.offset == edit.offset;
              }))
            fix.edits.push_back(std::move(edit));
        }
      }
  }

  bool load(const std::string &file) {
    if (texts.contains(file))
      return true;
    auto buffer = llvm::MemoryBuffer::getFile(file);
    if (!buffer)
      return false;
    texts[file] = (*buffer)->getBuffer().str();
    return true;
  }

  /// What the units read, and whether likely fixes are written: what was
  /// withdrawn rests on both.
  [[nodiscard]] std::string state() const {
    std::set<std::string> read;
    for (const auto &[key, unit] : units)
      for (const ReadFile &file : unit.files)
        read.insert(file.path + "\n" + file.hash);
    return llvm::utohexstr(llvm::xxh3_64bits(llvm::join(read, "\n"))) +
           (certainOnly ? "-certain" : "-likely");
  }

  /// What an earlier run in this place took out stays out, unless a file has
  /// changed since, or it did not write what goes with it.
  void remember() {
    const auto earlier = llvm::MemoryBuffer::getFile(work + "/weavec-fix.json");
    if (!earlier)
      return;
    llvm::Expected<llvm::json::Value> last =
        llvm::json::parse((*earlier)->getBuffer());
    if (!last)
      llvm::consumeError(last.takeError());
    const llvm::json::Object *object = last ? last->getAsObject() : nullptr;
    const llvm::json::Array *out =
        object == nullptr ? nullptr : object->getArray("withdrawn");
    if (out == nullptr || object->getString("state").value_or("") != state())
      return;
    for (const llvm::json::Value &each : *out)
      if (const llvm::json::Object *entry = each.getAsObject())
        withdrawn[entry->getString("fix").value_or("").str()] =
            entry->getString("fact").value_or("").str();
  }

  /// The hash the units recorded for `file` matches what is on disk.
  bool unchanged(const std::string &file) {
    if (!load(file))
      return false;
    const std::string hash = llvm::utohexstr(llvm::xxh3_64bits(texts[file]));
    for (const auto &[key, unit] : units)
      for (const ReadFile &read : unit.files)
        if (read.path == file && read.hash != hash) {
          llvm::errs() << "weavec: fix: '" << file
                       << "' changed since its ledger was written; build "
                          "again with -fweavec-safe-survey\n";
          return false;
        }
    return true;
  }

  /// The annotation that `text` begins with, its arguments included: nothing if
  /// it begins with none.
  static llvm::StringRef annotationAt(llvm::StringRef text) {
    if (!text.starts_with("WEAVEC_"))
      return {};
    const auto inWord = [](char c) { return llvm::isAlnum(c) || c == '_'; };
    std::size_t end = text.take_while(inWord).size();
    if (end < text.size() && text[end] == '(') {
      unsigned depth = 0;
      for (; end < text.size(); ++end) {
        depth += text[end] == '(' ? 1U : 0U;
        if (text[end] == ')' && --depth == 0)
          return text.take_front(end + 1);
      }
      return {};
    }
    return text.take_front(end);
  }

  /// Whether `added`, one annotation, is among those written at `offset` of
  /// `text`: two errors may ask for it, in words or at places of their own.
  static bool written(llvm::StringRef text, unsigned offset,
                      llvm::StringRef added) {
    added = added.trim();
    if (added.empty() || annotationAt(added) != added)
      return false;
    const std::size_t before = text.take_front(offset).find_last_of("*&,;{}");
    llvm::StringRef rest =
        text.drop_front(before == llvm::StringRef::npos ? 0 : before + 1);
    for (rest = rest.ltrim(); rest.starts_with("WEAVEC_");
         rest = rest.ltrim()) {
      const llvm::StringRef each = annotationAt(rest);
      if (each.empty())
        return false;
      if (each == added)
        return true;
      rest = rest.drop_front(each.size());
    }
    return false;
  }

  /// Inserts at each offset of the current text, keeping the record of
  /// what the fixer inserted in step.
  void insert(const std::string &file,
              std::vector<std::pair<unsigned, Inserted>> edits) {
    std::ranges::sort(edits, [](const auto &a, const auto &b) {
      return a.first != b.first ? a.first > b.first
                                : a.second.text > b.second.text;
    });
    std::string &text = texts[file];
    std::vector<Inserted> &record = inserted[file];
    // (An annotation that is moved stands in its old place until then.)
    const auto takenAway = [&](const auto &added) {
      const llvm::StringRef annotation = llvm::StringRef(added.text).trim();
      return llvm::any_of(edits, [&](const auto &each) {
        return llvm::StringRef(each.second.removed).contains(annotation);
      });
    };
    for (auto &[offset, edit] : edits) {
      if (offset > text.size() ||
          (!edit.removed.empty() &&
           text.compare(offset, edit.removed.size(), edit.removed) != 0) ||
          (edit.removed.empty() && !takenAway(edit) &&
           written(text, offset, edit.text)))
        continue;
      text.erase(offset, edit.removed.size());
      text.insert(offset, edit.text);
      // (Inside what was inserted before: each part of that is taken out for
      // itself.)
      for (std::size_t i = 0, count = record.size(); i < count; ++i) {
        Inserted &around = record[i];
        const std::size_t before =
            offset > around.offset ? offset - around.offset : 0;
        const std::size_t after = before + edit.removed.size();
        if (before == 0 || after >= around.text.size())
          continue;
        Inserted rest{.offset = around.offset + static_cast<unsigned>(after),
                      .text = around.text.substr(after),
                      .key = around.key,
                      .removed = {},
                      .rest = true};
        around.text.resize(before);
        record.push_back(std::move(rest));
      }
      for (Inserted &each : record)
        if (each.offset >= offset + edit.removed.size())
          each.offset = each.offset + static_cast<unsigned>(edit.text.size()) -
                        static_cast<unsigned>(edit.removed.size());
      edit.offset = offset;
      record.push_back(edit);
    }
  }

  /// Whether the file's first directive, which begins at `at`, is an include
  /// guard: nothing but comments comes after the `#endif` that ends it.
  /// (`#ifndef _GNU_SOURCE`, `#define _GNU_SOURCE`, `#endif` is none.)
  static bool guardsFile(llvm::StringRef text) {
    unsigned depth = 0;
    while (!text.empty()) {
      auto [line, rest] = text.split('\n');
      text = rest;
      line = line.trim();
      if (!line.consume_front("#"))
        continue;
      line = line.ltrim();
      if (line.starts_with("if"))
        ++depth;
      else if (line.starts_with("endif") && --depth == 0)
        break;
    }
    bool comment = false;
    while (!text.empty()) {
      auto [line, rest] = text.split('\n');
      text = rest;
      line = line.trim();
      if (!comment && !line.empty() && !line.starts_with("//") &&
          !line.starts_with("/*"))
        return false;
      if (!comment && line.starts_with("/*"))
        comment = true;
      comment = comment && !line.contains("*/");
    }
    return true;
  }

  /// Where WeaveC's include (and the file's mark) goes: after the file's
  /// last `#include` (before `limit`) outside every conditional but an
  /// include guard; without one, after the guard's `#define` or `#pragma
  /// once`, or at the start. An include inside a platform's `#if` is
  /// never the place (yaml-cpp's `dragonbox.h` has only such includes), but
  /// for the mark, after an `#if` that includes weavec.h itself (`#if
  /// __has_include(<weavec.h>)`).
  static unsigned includeAt(const std::string &text,
                            std::size_t limit = std::string::npos) {
    unsigned depth = 0;
    unsigned guarded = 0;
    unsigned after = 0;
    unsigned guard = 0;
    bool first = true;
    bool within = false;
    std::size_t at = 0;
    while (at < text.size()) {
      std::size_t end = text.find('\n', at);
      end = end == std::string::npos ? text.size() : end + 1;
      llvm::StringRef line = llvm::StringRef(text).slice(at, end).trim();
      const std::size_t begin = std::exchange(at, end);
      if (!line.consume_front("#"))
        continue;
      line = line.ltrim();
      // An include guard: the file's first directive, `#ifndef X`.
      if (first && line.starts_with("ifndef") &&
          guardsFile(llvm::StringRef(text).substr(begin)))
        guarded = 1;
      first = false;
      if (line.starts_with("if")) {
        ++depth;
      } else if (line.starts_with("endif") && depth > 0) {
        --depth;
        if (depth == guarded && std::exchange(within, false) && end <= limit)
          after = static_cast<unsigned>(end);
      } else if (end > limit) {
        continue;
      } else if (depth > guarded && line.starts_with("include") &&
                 line.contains("weavec.h")) {
        within = true;
      } else if (line.starts_with("include") && depth == guarded) {
        after = static_cast<unsigned>(end);
      } else if (guard == 0 &&
                 (line.starts_with("pragma once") ||
                  (line.starts_with("define") && depth == 1 && guarded == 1))) {
        guard = static_cast<unsigned>(end);
      }
    }
    return after != 0 ? after : guard;
  }

  /// Whether a line of the file says WEAVEC_SAFE_FILE.
  static bool marks(const std::string &text) {
    return llvm::any_of(llvm::split(text, '\n'), [](llvm::StringRef line) {
      line = line.trim();
      return line == "WEAVEC_SAFE_FILE" ||
             line.starts_with("WEAVEC_SAFE_FILE;");
    });
  }

  /// Whether a directive of the file includes `wanted`, itself or, to
  /// `depth`, by a header beside the file. (One that it includes only in some
  /// cases, as xxhash.h does its own source, says nothing of the others.)
  static bool includes(const std::string &file, llvm::StringRef text,
                       llvm::StringRef wanted, unsigned depth = 4) {
    unsigned conditions = 0;
    unsigned guard = 0;
    llvm::StringRef guardedBy;
    for (llvm::StringRef line : llvm::split(text, '\n')) {
      line = line.trim();
      if (!line.consume_front("#"))
        continue;
      line = line.ltrim();
      const llvm::StringRef tested = std::exchange(guardedBy, "");
      if (line.starts_with("if")) {
        if (++conditions == 1 && line.consume_front("ifndef"))
          guardedBy = line.trim();
      } else if (line.starts_with("endif") && conditions > 0) {
        --conditions;
        guard = std::min(guard, conditions);
      } else if (!tested.empty() && line.consume_front("define") &&
                 line.trim().take_until(llvm::isSpace) == tested) {
        guard = 1;
      }
      if (!line.consume_front("include"))
        continue;
      line = line.ltrim();
      if (line.size() > wanted.size() + 1 &&
          (line.front() == '<' || line.front() == '"') &&
          line.substr(1).starts_with(wanted) &&
          (line[wanted.size() + 1] == '>' || line[wanted.size() + 1] == '"'))
        return true;
      if (depth == 0 || conditions > guard || !line.consume_front("\""))
        continue;
      llvm::SmallString<256> header(llvm::sys::path::parent_path(file));
      llvm::sys::path::append(header,
                              line.take_until([](char c) { return c == '"'; }));
      if (auto read = llvm::MemoryBuffer::getFile(header);
          read &&
          includes(header.str().str(), (*read)->getBuffer(), wanted, depth - 1))
        return true;
    }
    return false;
  }

  /// Writes the fixes of round `round`; the files it changed.
  std::set<std::string> apply(const std::map<std::string, RuleFix> &fixes,
                              unsigned round) {
    std::map<std::string, std::vector<std::pair<unsigned, Inserted>>> byFile;
    // The files with an edit that needs weavec.h, and where the first is.
    std::map<std::string, unsigned> include;
    std::map<std::string, std::set<std::string>> headers;
    for (const auto &[key, fix] : fixes)
      for (const FixEdit &edit : fix.edits) {
        byFile[edit.file].push_back({edit.offset,
                                     {.offset = 0,
                                      .text = edit.text,
                                      .key = key,
                                      .removed = edit.removed}});
        if (edit.needsInclude) {
          const auto [at, added] = include.try_emplace(edit.file, edit.offset);
          at->second = std::min(at->second, edit.offset);
        }
        if (!edit.header.empty())
          headers[edit.file].insert(edit.header);
      }
    std::set<std::string> changed;
    for (auto &[file, edits] : byFile) {
      // Identical edits from several units, once.
      std::ranges::sort(edits, [](const auto &a, const auto &b) {
        return std::tie(a.first, a.second.text, a.second.removed) <
               std::tie(b.first, b.second.text, b.second.removed);
      });
      const auto same = [](const auto &a, const auto &b) {
        return a.first == b.first && a.second.text == b.second.text &&
               a.second.removed == b.second.removed;
      };
      edits.erase(std::ranges::unique(edits, same).begin(), edits.end());
      const unsigned first = edits.front().first;
      for (const std::string &header : headers[file])
        if (!includes(file, texts[file], header))
          edits.push_back({includeAt(texts[file], first),
                           {.offset = 0,
                            .text = "#include <" + header + ">\n",
                            .key = header + "@" + std::to_string(round)}});
      // (One below the edit, or in a header that is included below it, does not
      // define the macros there.)
      if (const auto needs = include.find(file);
          needs != include.end() &&
          !includes(file,
                    llvm::StringRef(texts[file]).take_front(needs->second),
                    "weavec.h"))
        edits.push_back({includeAt(texts[file], first),
                         {.offset = 0,
                          .text = "#include <weavec.h>\n",
                          .key = "include@" + std::to_string(round)}});
      insert(file, std::move(edits));
      changed.insert(file);
    }
    for (const auto &[key, fix] : fixes) {
      applied[key] = fix;
      appliedIn[key] = round;
    }
    return changed;
  }

  bool save(const std::set<std::string> &files) {
    for (const std::string &file : files) {
      std::error_code ec;
      llvm::raw_fd_ostream out(file, ec);
      if (ec) {
        llvm::errs() << "weavec: fix: cannot write '" << file
                     << "': " << ec.message() << '\n';
        return false;
      }
      out << texts[file];
    }
    return true;
  }

  /// Takes out what the fixer inserted for `key` (in `inFile`, if given); the
  /// files it changed.
  std::set<std::string> takeOut(const std::string &key,
                                const std::string &inFile = "") {
    std::set<std::string> changed;
    for (auto &[file, record] : inserted) {
      if (!inFile.empty() && file != inFile)
        continue;
      std::string &text = texts[file];
      for (std::size_t i = record.size(); i-- > 0;) {
        if (record[i].key != key)
          continue;
        const Inserted gone = record[i];
        if (text.compare(gone.offset, gone.text.size(), gone.text) == 0) {
          text.erase(gone.offset, gone.text.size());
          text.insert(gone.offset, gone.removed);
        }
        record.erase(record.begin() + static_cast<std::ptrdiff_t>(i));
        for (Inserted &each : record)
          if (each.offset > gone.offset)
            each.offset = each.offset +
                          static_cast<unsigned>(gone.removed.size()) -
                          static_cast<unsigned>(gone.text.size());
        changed.insert(file);
      }
    }
    return changed;
  }

  //===--------------------------------------------------------------------===//
  // Errors before and after
  //===--------------------------------------------------------------------===//

  /// The units' errors, each once (a header's are every includer's).
  std::map<std::string, const RuleError *> errors() const {
    std::map<std::string, const RuleError *> all;
    for (const auto &[key, unit] : units)
      for (const RuleError &error : unit.errors)
        all.emplace(error.file + ":" + std::to_string(error.line) + ":" +
                        std::to_string(error.column) + " " + error.rule + " " +
                        error.message,
                    &error);
    return all;
  }

  /// RFC 0056 §8: the declarations whose bound is found, each once.
  std::set<std::string> foundBounds() const {
    std::set<std::string> all;
    for (const auto &[key, unit] : units)
      for (const FoundBound &found : unit.found)
        all.insert(found.declaration.empty()
                       ? found.file + "\n" + found.of + "\n" + found.name
                       : found.declaration);
    return all;
  }

  /// An error's identity across edits, which move lines and columns.
  static std::string identity(const RuleError &error) {
    return error.rule + "|" + error.message + "|" + error.owner + "|" +
           error.ownerFile;
  }

  std::multiset<std::string> withoutFix() const {
    std::multiset<std::string> found;
    for (const auto &[key, error] : errors())
      if (error->fixes.empty())
        found.insert(identity(*error));
    return found;
  }

  /// §6 step 5: the likely fixes a new error with no fix names, by its
  /// subjects or by a name its message quotes.
  /// `owners`: those that make owners, or the others.
  std::set<std::string> blamed(const std::multiset<std::string> &before,
                               bool owners, llvm::json::Array &reasons) const {
    std::multiset<std::string> seen;
    std::set<std::string> blame;
    for (const auto &[key, error] : errors()) {
      if (!error->fixes.empty())
        continue;
      const std::string id = identity(*error);
      seen.insert(id);
      if (seen.count(id) <= before.count(id))
        continue;
      const auto isSubject = [&](const RuleFix &fix) {
        return llvm::is_contained(error->subjects, fix.declaration) ||
               // (A statement written about a local.)
               (fix.aspect == "slot" &&
                llvm::any_of(fix.because, [&](const std::string &each) {
                  return llvm::is_contained(error->subjects, each);
                }));
      };
      // (Which says more than a name that it quotes, which another
      // declaration may have too: RFC 0061 amendment 19.)
      const bool said = llvm::any_of(applied, [&](const auto &each) {
        return each.second.level == "likely" && isSubject(each.second);
      });
      // RFC 0061 amendment 75: a release that the fixer wrote, where the block
      // turned out to have an owner.
      const std::set<std::string> here =
          owners || error->rule != "owner-moved"
              ? std::set<std::string>()
              : writtenAt(error->file, error->line, error->column);
      for (const auto &[fixKey, fix] : applied) {
        if (here.contains(fixKey) && fix.aspect == "slot") {
          blame.insert(fixKey);
          reasons.push_back(
              llvm::json::Object{{.K = "fix", .V = fixKey},
                                 {.K = "error", .V = errorJson(*error)}});
          continue;
        }
        if (fix.level != "likely" || makesOwner(fix) != owners)
          continue;
        std::string name = fix.name;
        if (const std::size_t scope = name.rfind("::");
            scope != std::string::npos)
          name = name.substr(scope + 2);
        const bool subject = isSubject(fix);
        // A member made a view's: the errors of the rules for views name
        // the member or its class, not the declaration (RFC 0049,
        // unresolved question 3).
        const std::string owner =
            fix.name.find("::") == std::string::npos
                ? ""
                : fix.name.substr(0, fix.name.rfind("::"));
        const bool quoted =
            !said && fix.aspect == "borrowed" &&
            (error->message.find("'" + name + "'") != std::string::npos ||
             (!owner.empty() &&
              error->message.find("'" + owner + "'") != std::string::npos));
        if (subject || quoted) {
          blame.insert(fixKey);
          reasons.push_back(
              llvm::json::Object{{.K = "fix", .V = fixKey},
                                 {.K = "error", .V = errorJson(*error)}});
        }
      }
    }
    return blame;
  }

  /// RFC 0061 amendment 31: those of `fixes`, just written, that did not end
  /// their error: the rules ask for the same statement again, after it.
  std::set<std::string>
  repeated(const std::map<std::string, RuleFix> &fixes) const {
    std::map<std::pair<std::string, std::string>, std::set<unsigned>> asked;
    for (const auto &[key, error] : errors())
      for (const RuleFix &fix : error->fixes)
        if (fix.aspect == "slot" && fix.level != "choice")
          for (const FixEdit &edit : fix.edits)
            asked[{edit.file, edit.text}].insert(edit.offset);
    std::set<std::string> found;
    for (const auto &[file, all] : inserted)
      for (const Inserted &each : all) {
        const auto fix = fixes.find(each.key);
        const auto again = asked.find({file, each.text});
        if (fix != fixes.end() && fix->second.aspect == "slot" &&
            again != asked.end() &&
            again->second.contains(each.offset +
                                   static_cast<unsigned>(each.text.size())))
          found.insert(each.key);
      }
    return found;
  }

  /// RFC 0061 amendment 69: the annotations written by the fixer that the rules
  /// say are for nothing (`bad-annotation`), as what they rested on is gone:
  /// the last one before the name that each error is at.
  std::set<std::string> forNothing() const {
    std::set<std::string> found;
    for (const auto &[key, error] : errors()) {
      const auto text = texts.find(error->file);
      const auto record = inserted.find(error->file);
      if (error->rule != "bad-annotation" || text == texts.end() ||
          record == inserted.end())
        continue;
      std::size_t begin = 0;
      for (unsigned each = 1; each < error->line && begin != std::string::npos;
           ++each) {
        begin = text->second.find('\n', begin);
        begin += begin == std::string::npos ? 0 : 1;
      }
      if (begin == std::string::npos)
        continue;
      const std::size_t at = begin + error->column - 1;
      const Inserted *last = nullptr;
      for (const Inserted &each : record->second)
        if (each.offset >= begin && each.offset + each.text.size() <= at &&
            applied.contains(each.key) &&
            (last == nullptr || each.offset > last->offset))
          last = &each;
      // (With nothing but the annotation between the two.)
      if (last != nullptr && llvm::StringRef(text->second)
                                 .slice(last->offset + last->text.size(), at)
                                 .trim(" *&")
                                 .empty())
        found.insert(last->key);
    }
    return found;
  }

  static bool makesOwner(const RuleFix &fix) {
    return llvm::StringRef(fix.aspect).starts_with("owned");
  }

  /// Takes out what was written for the owner `key` states: a slot that is
  /// assigned null because a local took its block is not to be when the local
  /// only borrows it. The rules may ask for it again.
  std::set<std::string> takeOutFor(const std::string &key) {
    std::set<std::string> changed;
    const auto found = applied.find(key);
    if (found == applied.end() || !makesOwner(found->second))
      return changed;
    const std::string declaration = found->second.declaration;
    std::vector<std::string> gone;
    for (const auto &[each, fix] : applied)
      if (llvm::is_contained(fix.because, declaration))
        gone.push_back(each);
    for (const std::string &each : gone) {
      changed.merge(takeOut(each));
      applied.erase(each);
    }
    return changed;
  }

  /// Takes out the includes the fixer added to `files` where no fix of its is
  /// left.
  void dropIncludes(const std::set<std::string> &files, unsigned last) {
    for (const std::string &file : files)
      if (llvm::all_of(inserted[file], [](const Inserted &each) {
            return llvm::StringRef(each.key).starts_with("include@");
          }))
        for (unsigned each = 1; each <= last; ++each)
          std::ignore = takeOut("include@" + std::to_string(each), file);
  }

  /// RFC 0061 amendment 99: an owner was taken out of `files`. What was written
  /// in their functions may have been for it, as far as its uses go (`keep =
  /// first ? a : b;` as an `if` that clears each): it is taken out too, and the
  /// rules ask again for what is right without it. False if they could not be
  /// run.
  bool askAgain(const std::set<std::string> &files, unsigned round) {
    std::vector<std::pair<unsigned, std::string>> again;
    for (const auto &[key, fix] : applied)
      if ((fix.aspect == "slot" || fix.aspect == "order") &&
          llvm::any_of(fix.edits, [&](const FixEdit &edit) {
            return files.contains(edit.file);
          }))
        again.emplace_back(appliedIn[key], key);
    if (again.empty())
      return true;
    // (One may stand inside what another one wrote before.)
    std::ranges::sort(again, std::greater<>());
    std::set<std::string> changed;
    for (const auto &[when, key] : again) {
      changed.merge(takeOut(key));
      applied.erase(key);
    }
    dropIncludes(changed, round);
    return save(changed) && rerun(changed);
  }
  /// The round in which each fix was written.
  std::map<std::string, unsigned> appliedIn;

  /// RFC 0061 §6: an owner is one link of a chain (what a parameter releases,
  /// its callers hold), so it is judged when nothing is left to write: one
  /// that left an error with no fix is taken out, unless there are more
  /// errors without it. `judged`: those decided before. False if the rules
  /// could not be run.
  bool judgeOwners(const std::multiset<std::string> &before, unsigned round,
                   std::set<std::string> &judged, std::set<std::string> &gone,
                   llvm::json::Array &reasons) {
    for (const std::string &key : blamed(before, /*owners=*/true, reasons)) {
      if (!judged.insert(key).second)
        continue;
      const std::size_t with = errors().size();
      const auto keptUnits = units;
      const auto keptTexts = texts;
      const auto keptInserted = inserted;
      const auto keptApplied = applied;
      std::set<std::string> changed = takeOutFor(key);
      changed.merge(takeOut(key));
      dropIncludes(changed, round);
      if (!save(changed) || !rerun(changed))
        return false;
      // (What was written for what this owned, and now is for nothing.)
      const std::set<std::string> others =
          broken.empty() ? forNothing() : std::set<std::string>();
      if (!others.empty()) {
        std::set<std::string> again;
        for (const std::string &each : others) {
          again.merge(takeOut(each));
          applied.erase(each);
        }
        dropIncludes(again, round);
        if (!save(again) || !rerun(again))
          return false;
        changed.merge(again);
      }
      if (broken.empty() && errors().size() <= with) {
        withdrawn[key] = applied[key].fact;
        applied.erase(key);
        gone.insert(key);
        if (!askAgain(changed, round))
          return false;
        continue;
      }
      units = keptUnits;
      texts = keptTexts;
      inserted = keptInserted;
      applied = keptApplied;
      broken.clear();
      if (!save(changed))
        return false;
    }
    return true;
  }

  /// RFC 0049 amendment 27: `WEAVEC_ESCAPES` on a parameter asks for it on
  /// those of the callers that pass their own, and each of these is certain.
  /// Where the chain ended in more errors than the `before` there were, and
  /// there are fewer without it, what it began with is not kept but lent, and
  /// all of it is taken out. False if the rules could not be run.
  bool judgeKept(std::size_t before, unsigned round,
                 std::set<std::string> &gone, llvm::json::Array &reasons) {
    const std::size_t with = errors().size();
    std::set<std::string> keys;
    for (const auto &[key, fix] : applied)
      if (fix.aspect == "escapes" ||
          (fix.aspect == "copy" &&
           llvm::StringRef(fix.fact).starts_with("WEAVEC_ESCAPES")))
        keys.insert(key);
    if (with <= before || keys.empty() || keptJudged)
      return true;
    keptJudged = true;
    const auto keptUnits = units;
    const auto keptTexts = texts;
    const auto keptInserted = inserted;
    std::set<std::string> changed;
    for (const std::string &key : keys)
      changed.merge(takeOut(key));
    dropIncludes(changed, round);
    if (!save(changed) || !rerun(changed))
      return false;
    if (broken.empty() && errors().size() < with) {
      for (const std::string &key : keys) {
        withdrawn[key] = applied[key].fact;
        applied.erase(key);
        reasons.push_back(llvm::json::Object{{.K = "fix", .V = key},
                                             {.K = "chain", .V = true}});
      }
      gone.merge(keys);
      return true;
    }
    units = keptUnits;
    texts = keptTexts;
    inserted = keptInserted;
    broken.clear();
    return save(changed);
  }
  bool keptJudged = false;

  //===--------------------------------------------------------------------===//
  // Marking ready files (C5)
  //===--------------------------------------------------------------------===//

  std::set<std::string> ready() const {
    std::map<std::string, std::pair<bool, bool>> files; // any open, all clean
    std::set<std::tuple<std::string, unsigned, std::string>> erring;
    std::set<std::string> globals;
    for (const auto &[key, error] : errors()) {
      if (!error->surveyed)
        continue;
      if (error->global)
        globals.insert(error->ownerFile);
      else
        erring.insert({error->ownerFile, error->ownerLine, error->owner});
    }
    for (const auto &[key, unit] : units)
      for (const LedgerFunction &function : unit.functions) {
        auto &[open, clean] =
            files.try_emplace(function.file, false, true).first->second;
        if (function.tier == "safe")
          continue;
        open = true;
        clean =
            clean && function.surveyed &&
            !erring.contains({function.file, function.line, function.function});
      }
    std::set<std::string> found;
    for (const auto &[file, state] : files)
      if (state.first && state.second && !globals.contains(file) &&
          allowed(file) && llvm::sys::fs::exists(file))
        found.insert(file);
    return found;
  }

  std::set<std::string> markReady() {
    std::set<std::string> changed;
    for (const std::string &file : ready()) {
      if (!load(file) || !unchanged(file) || marks(texts[file]))
        continue;
      const std::string text =
          std::string(includes(file, texts[file], "weavec.h")
                          ? ""
                          : "#include <weavec.h>\n") +
          "WEAVEC_SAFE_FILE\n";
      insert(file, {{includeAt(texts[file]),
                     {.offset = 0, .text = text, .key = "mark"}}});
      marked.push_back(file);
      changed.insert(file);
    }
    return changed;
  }

  //===--------------------------------------------------------------------===//
  // The dry run's diff
  //===--------------------------------------------------------------------===//

  void diff(const std::map<std::string, RuleFix> &fixes) {
    // Each offset's insertions, and the bytes a removal there takes out.
    std::map<
        std::string,
        std::map<unsigned, std::pair<std::vector<std::string>, std::size_t>>>
        byFile;
    for (const auto &[key, fix] : fixes)
      for (const FixEdit &edit : fix.edits) {
        auto &at = byFile[edit.file][edit.offset];
        at.first.push_back(edit.text);
        at.second = std::max(at.second, edit.removed.size());
      }
    for (auto &[file, edits] : byFile) {
      if (!load(file))
        continue;
      const std::string &text = texts[file];
      llvm::outs() << "--- " << file << "\n+++ " << file << '\n';
      std::map<std::size_t, std::size_t> lines; // start -> end of each line
      for (const auto &[offset, inserts] : edits) {
        const std::size_t start =
            offset == 0 ? 0 : text.rfind('\n', offset - 1) + 1;
        lines.try_emplace(start, text.find('\n', offset));
      }
      for (const auto &[start, end] : lines) {
        const std::string old = text.substr(
            start, (end == std::string::npos ? text.size() : end) - start);
        std::string now;
        std::size_t at = start;
        for (const auto &[offset, change] : edits) {
          if (offset < start || offset > start + old.size() || offset < at)
            continue;
          now += text.substr(at, offset - at);
          for (const std::string &each : change.first)
            now += each;
          at =
              std::min<std::size_t>(offset + change.second, start + old.size());
        }
        now += text.substr(at, start + old.size() - at);
        const unsigned line = static_cast<unsigned>(
            std::count(text.begin(),
                       text.begin() + static_cast<std::ptrdiff_t>(start),
                       '\n') +
            1);
        llvm::outs() << "@@ -" << line << " +" << line << " @@\n-" << old
                     << "\n+" << now << '\n';
      }
    }
  }
};

} // namespace

static constexpr llvm::StringLiteral FixHelp =
    R"(weavec fix [options] [<path>...] [-- <flags>...]

Writes the fixes that the errors of the project carry: finds its sources as
'weavec check' does (or reads the ledgers named, which a build wrote with
-fweavec-safe-survey -fweavec-ledger=<dir>/), writes the certain fixes and the
likely ones that agree, runs the rules again on what an edit reached, takes
out a likely fix that brings an error with no fix, and repeats until nothing
changes. Files left with no error are marked WEAVEC_SAFE_FILE. What is left
needs a decision: 'weavec check' prints it.

  -p <path>                  the compile database, or its directory
  --dry-run                  print what the first round would write
  --level=certain|likely     write only the certain fixes, or both (likely)
  --no-mark                  mark no file
  --only=<path>,...          write only in these files and directories
  --rounds=<n>               stop after n rounds (16)
  --bounds[=certain|likely]  write instead the bounds that are found when safe
                             functions run: those the evidence makes certain,
                             or the likely ones too
  -j<n>                      compile n files at once
)";

int runFix(llvm::ArrayRef<const char *> operands,
           const std::string &executable) {
  Fixer fixer;
  fixer.executable = executable;
  fixer.jobs = defaultJobs();
  std::vector<std::string> paths;
  ProjectQuery query;
  std::string level;
  for (std::size_t i = 0; i < operands.size(); ++i) {
    const llvm::StringRef arg = operands[i];
    llvm::StringRef value = arg;
    const auto wrong = [&](llvm::StringRef what) {
      llvm::errs() << "weavec: fix: " << what << " '" << arg
                   << "' ('weavec fix --help' lists the options)\n";
      return 2;
    };
    if (arg == "--") {
      query.flagsGiven = true;
      for (++i; i < operands.size(); ++i)
        query.flags.emplace_back(operands[i]);
    } else if (arg == "--help" || arg == "-h") {
      llvm::outs() << FixHelp;
      return 0;
    } else if (arg == "--dry-run") {
      fixer.dryRun = true;
    } else if (arg == "--level=certain" || arg == "--level=likely") {
      level = value.split('=').second.str();
    } else if (arg == "--no-mark") {
      fixer.mark = false;
    } else if (arg == "--bounds" || arg == "--bounds=certain" ||
               arg == "--bounds=likely") {
      // RFC 0056 §8: no file is marked, since no function's tier changes.
      fixer.bounds = true;
      fixer.certainOnly = arg != "--bounds=likely";
      fixer.mark = false;
    } else if (value.consume_front("--only=")) {
      for (llvm::StringRef each : llvm::split(value, ','))
        fixer.only.push_back(absoluteFrom(each));
    } else if (value.consume_front("--rounds=")) {
      if (value.getAsInteger(10, fixer.rounds) || fixer.rounds == 0)
        return wrong("not a number of rounds:");
    } else if (arg == "-p") {
      if (++i == operands.size())
        return wrong("no path after");
      query.database = operands[i];
    } else if (value.consume_front("-j")) {
      if (value.empty() && i + 1 < operands.size())
        value = operands[++i];
      if (value.getAsInteger(10, fixer.jobs) || fixer.jobs == 0)
        return wrong("not a number of jobs:");
    } else if (arg.starts_with("-")) {
      return wrong("unknown option");
    } else if (namesLedgers(arg)) {
      ledgersOf(arg, paths);
    } else {
      query.paths.push_back(arg.str());
    }
  }
  if (!level.empty())
    fixer.certainOnly = level == "certain";
  Project project;
  if (paths.empty()) {
    if (std::string why; !findProject(query, project, why)) {
      llvm::errs() << "weavec: fix: " << why << '\n';
      return 2;
    }
  } else if (!query.paths.empty()) {
    llvm::errs() << "weavec: fix: '" << query.paths.front()
                 << "' is not a ledger, and the others are\n";
    return 2;
  }
  llvm::SmallString<256> work;
  if (!paths.empty()) {
    // Beside the ledgers' directory (a directory operand, or the first
    // ledger's), so that neither the fixer nor the audit reads its runs as
    // the project's ledgers.
    llvm::StringRef first = llvm::sys::path::parent_path(paths.front());
    for (const char *operand : operands)
      if (llvm::sys::fs::is_directory(operand) &&
          first.starts_with(llvm::StringRef(operand).rtrim("/")))
        first = llvm::StringRef(operand).rtrim("/");
    work = llvm::sys::path::parent_path(first);
    llvm::sys::path::append(work, "weavec-fix");
  } else if (!project.database.empty()) {
    // RFC 0059 amendment 13: a project's in the cache, by its database, with
    // nothing left among its files.
    // (By what is asked for too: two runs on different files of one project
    // may go on at the same time.)
    std::string asked = project.database;
    for (const std::string &path : query.paths)
      asked += "\n" + absoluteFrom(path);
    work = cacheDirectory("fix-" WEAVEC_VERSION_STRING "/" +
                          llvm::utohexstr(llvm::xxh3_64bits(asked),
                                          /*LowerCase=*/true));
  }
  if (work.empty()) {
    std::ignore = llvm::sys::fs::createUniqueDirectory("weavec-fix", work);
  }
  const bool own = paths.empty();
  // Absolute: the compiles run in their own directories.
  std::ignore = llvm::sys::fs::make_absolute(work);
  std::ignore = llvm::sys::fs::create_directories(work);
  fixer.work = work.str().str();
  // RFC 0059 §8: the project's units, surveyed first.
  std::set<Fixer::Survey> surveys;
  for (const ProjectUnit &unit : project.units) {
    if (unit.foreign)
      continue;
    std::vector<std::string> flags = unit.flags;
    flags.push_back(unit.source);
    surveys.emplace(unit.directory, std::move(flags), unit.cxx);
  }
  if (!surveys.empty()) {
    if (!fixer.runAll(surveys, ""))
      return 1;
    if (!fixer.broken.empty() && !fixer.dryRun)
      if (const std::size_t moved = fixer.placeAnnotations(surveys);
          moved != 0) {
        llvm::outs() << "weavec: fix: " << counted(moved, "annotation")
                     << " moved to the side of the name it is for\n";
        fixer.units.clear();
        if (!fixer.runAll(surveys, ""))
          return 1;
      }
    // (The others are fixed all the same, and not those: an annotation that a
    // header gets is not checked there.)
    if (fixer.unread.size() == surveys.size()) {
      llvm::errs() << "weavec: fix: a source does not compile: " << fixer.broken
                   << '\n';
      return 1;
    }
    std::map<std::string, std::size_t> said;
    for (const std::string &each : fixer.unread)
      ++said[each];
    for (const auto &[message, times] : said) {
      llvm::errs() << "weavec: fix: left out, as it does not compile: "
                   << message;
      if (times > 1)
        llvm::errs() << " (and " << counted(times - 1, "other file")
                     << " for the same reason)";
      llvm::errs() << '\n';
    }
    fixer.broken.clear();
  }
  for (const std::string &path : paths)
    if (!fixer.read(path))
      return 1;
  if (fixer.units.empty()) {
    llvm::errs() << "weavec: fix: no ledger to read\n";
    return 1;
  }
  fixer.remember();
  const std::size_t before = fixer.errors().size();
  const std::size_t foundBefore = fixer.foundBounds().size();
  std::map<std::string, std::string> choices;
  // §6: on every exit once a round may have written, the units as the
  // rules last left them (one ledger the audit reads) and the log.
  const std::string log = fixer.work + "/weavec-fix.json";
  const auto leave = [&](int status) {
    // A project's compiles are read, and in nobody's way.
    if (own)
      for (unsigned run = 1; run <= fixer.run; ++run)
        std::ignore = llvm::sys::fs::remove_directories(fixer.work + "/run-" +
                                                        std::to_string(run));
    llvm::json::Array latest;
    for (auto &[key, unit] : fixer.units)
      latest.push_back(unit.raw);
    std::ignore = llvm::sys::fs::create_directories(fixer.work + "/ledger");
    std::error_code ec;
    llvm::raw_fd_ostream ledger(fixer.work + "/ledger/fixed.ledger.json", ec);
    ledger << llvm::formatv("{0:2}",
                            llvm::json::Value(llvm::json::Object{
                                {.K = "schema", .V = "weavec-ledger"},
                                {.K = "version", .V = EnforcementLedgerVersion},
                                {.K = "units", .V = std::move(latest)}}))
           << '\n';
    llvm::json::Array withdrawn;
    for (const auto &[key, fact] : fixer.withdrawn)
      withdrawn.push_back(
          llvm::json::Object{{.K = "fix", .V = key}, {.K = "fact", .V = fact}});
    llvm::json::Object chosen; // each declaration's facts
    for (const auto &[key, text] : choices)
      chosen[key] = text;
    llvm::raw_fd_ostream out(log, ec);
    out << llvm::formatv(
               "{0:2}",
               llvm::json::Value(llvm::json::Object{
                   {.K = "schema", .V = "weavec-fix"},
                   {.K = "version", .V = 1},
                   {.K = "status", .V = status},
                   {.K = "state", .V = fixer.state()},
                   {.K = "rounds", .V = llvm::json::Array(fixer.log)},
                   {.K = "withdrawn", .V = std::move(withdrawn)},
                   {.K = "choices", .V = std::move(chosen)},
                   {.K = "marked", .V = llvm::json::Array(fixer.marked)},
                   {.K = "errorsBefore",
                    .V = static_cast<std::int64_t>(before)},
                   {.K = "errorsAfter",
                    .V = static_cast<std::int64_t>(fixer.errors().size())}}))
        << '\n';
    return status;
  };
  const std::multiset<std::string> atFirst = fixer.withoutFix();
  std::set<std::string> judged;
  for (unsigned round = 1; round <= fixer.rounds; ++round) {
    choices.clear();
    std::map<std::string, RuleFix> fixes = fixer.merge(choices);
    if (fixer.dryRun) {
      fixer.diff(fixes);
      return 0;
    }
    if (fixes.empty()) {
      std::set<std::string> gone;
      llvm::json::Array reasons;
      if (!fixer.bounds &&
          !fixer.judgeOwners(atFirst, round, judged, gone, reasons))
        return leave(1);
      const std::size_t owners = gone.size();
      if (gone.empty() && !fixer.bounds &&
          !fixer.judgeKept(before, round, gone, reasons))
        return leave(1);
      if (gone.empty() && !fixer.bounds) {
        choices.clear();
        fixes = fixer.merge(choices, /*late=*/true);
      }
      if (gone.empty() && fixes.empty()) {
        llvm::outs() << "weavec: fix: round " << round
                     << ": nothing to apply\n";
        break;
      }
      if (!gone.empty()) {
        fixer.log.push_back(
            llvm::json::Object{{.K = "round", .V = round},
                               {.K = "applied", .V = llvm::json::Array{}},
                               {.K = "withdrawn", .V = std::move(reasons)}});
        llvm::outs() << "weavec: fix: round " << round << ": "
                     << (owners != 0 ? counted(owners, "owner")
                                     : counted(gone.size(), "annotation"))
                     << " withdrawn; "
                     << counted(fixer.errors().size(), "error") << " after\n";
        continue;
      }
    }
    // §6 step 2: a file changed since its ledger stops the fixer before
    // anything of the round is written.
    for (const auto &[key, fix] : fixes)
      for (const FixEdit &edit : fix.edits)
        if (!fixer.unchanged(edit.file))
          return leave(1);
    const std::multiset<std::string> open = fixer.withoutFix();
    const std::set<std::string> changed = fixer.apply(fixes, round);
    if (!fixer.save(changed))
      return leave(1);
    if (!fixer.rerun(changed)) {
      // The rules could not be run: the round is taken out again.
      for (const auto &[key, fix] : fixes)
        std::ignore = fixer.takeOut(key);
      std::ignore = fixer.takeOut("include@" + std::to_string(round));
      std::ignore = fixer.save(changed);
      return leave(1);
    }
    llvm::json::Array reasons;
    // An edit that does not parse is taken out alone, if the compiler says
    // where it is.
    for (unsigned tries = 0; tries < 8 && !fixer.broken.empty(); ++tries) {
      const std::set<std::string> wrong = fixer.writtenWhereBroken(fixes);
      if (wrong.empty())
        break;
      llvm::errs() << "weavec: fix: round " << round << ": took out "
                   << counted(wrong.size(), "edit")
                   << " that broke a compile: " << fixer.broken << '\n';
      std::set<std::string> again;
      for (const std::string &key : wrong) {
        reasons.push_back(llvm::json::Object{
            {.K = "fix", .V = key}, {.K = "broke", .V = fixer.broken}});
        fixer.withdrawn[key] = fixes.at(key).fact;
        again.merge(fixer.takeOutFor(key));
        fixer.applied.erase(key);
        again.merge(fixer.takeOut(key));
        fixes.erase(key);
      }
      fixer.dropIncludes(again, round);
      if (again.empty() || !fixer.save(again) || !fixer.rerun(again))
        return leave(1);
    }
    const std::size_t alone = reasons.size();
    // §6 step 5: a likely fix that brought an error with no fix.
    std::set<std::string> blame = fixer.blamed(open, /*owners=*/false, reasons);
    if (fixer.broken.empty())
      for (const std::string &key : fixer.repeated(fixes))
        if (blame.insert(key).second)
          reasons.push_back(llvm::json::Object{{.K = "fix", .V = key},
                                               {.K = "again", .V = true}});
    std::set<std::string> back;
    if (!fixer.broken.empty()) {
      llvm::errs() << "weavec: fix: round " << round
                   << " broke a compile, and is taken out: " << fixer.broken
                   << '\n';
      // What it broke, for the log's reader.
      const std::string kept =
          fixer.work + "/broken-" + std::to_string(round) + "/";
      std::ignore = llvm::sys::fs::create_directories(kept);
      for (const std::string &file : changed) {
        std::error_code error;
        llvm::raw_fd_ostream out(kept + llvm::sys::path::filename(file).str(),
                                 error);
        out << fixer.texts[file];
      }
      // Its likely fixes are withdrawn and its certain ones tried again
      // without them; certain ones that break a compile alone, withdrawn.
      const bool likely = llvm::any_of(fixes, [](const auto &each) {
        return each.second.level == "likely";
      });
      for (const auto &[key, fix] : fixes) {
        if (likely && fix.level == "certain") {
          fixer.applied.erase(key);
          back.merge(fixer.takeOut(key));
          continue;
        }
        blame.insert(key);
        reasons.push_back(llvm::json::Object{
            {.K = "fix", .V = key}, {.K = "broke", .V = fixer.broken}});
      }
      back.merge(fixer.takeOut("include@" + std::to_string(round)));
    }
    for (const std::string &key : blame) {
      fixer.withdrawn[key] =
          fixer.applied.contains(key) ? fixer.applied[key].fact : "";
      back.merge(fixer.takeOutFor(key));
      fixer.applied.erase(key);
      back.merge(fixer.takeOut(key));
    }
    fixer.dropIncludes(back, round);
    if (!back.empty() && (!fixer.save(back) || !fixer.rerun(back)))
      return leave(1);
    if (!fixer.broken.empty()) {
      llvm::errs() << "weavec: fix: a compile still fails: " << fixer.broken
                   << '\n';
      return leave(1);
    }
    unsigned certain = 0;
    unsigned edits = 0;
    llvm::json::Array written;
    for (const auto &[key, fix] : fixes) {
      certain += fix.level == "certain" ? 1 : 0;
      edits += static_cast<unsigned>(fix.edits.size());
      written.push_back(fixJson(fix));
    }
    fixer.log.push_back(
        llvm::json::Object{{.K = "round", .V = round},
                           {.K = "applied", .V = std::move(written)},
                           {.K = "withdrawn", .V = std::move(reasons)}});
    llvm::outs() << "weavec: fix: round " << round << ": "
                 << counted(edits, "edit") << " in "
                 << counted(changed.size(), "file") << " (" << certain
                 << " certain, " << fixes.size() - certain << " likely)";
    if (alone + blame.size() != 0)
      llvm::outs() << ", " << alone + blame.size() << " withdrawn";
    if (fixer.bounds)
      llvm::outs() << "; " << counted(fixer.foundBounds().size(), "bound")
                   << " found after\n";
    else
      llvm::outs() << "; " << counted(fixer.errors().size(), "error")
                   << " after\n";
  }
  if (fixer.mark) {
    const std::set<std::string> changed = fixer.markReady();
    if (!changed.empty() && (!fixer.save(changed) || !fixer.rerun(changed)))
      return leave(1);
    if (!fixer.broken.empty()) {
      llvm::errs() << "weavec: fix: WEAVEC_SAFE_FILE broke a compile, and is "
                      "taken out: "
                   << fixer.broken << '\n';
      const std::set<std::string> back = fixer.takeOut("mark");
      fixer.marked.clear();
      if (!fixer.save(back) || !fixer.rerun(back))
        return leave(1);
    } else if (!changed.empty()) {
      llvm::outs() << "weavec: fix: marked " << counted(changed.size(), "file")
                   << " WEAVEC_SAFE_FILE\n";
    }
  }
  unsigned choice = 0;
  unsigned none = 0;
  const auto after = fixer.errors();
  for (const auto &[key, error] : after)
    ++(error->fixes.empty() ? none : choice);
  std::size_t edits = 0;
  std::set<std::string> files;
  for (const auto &[file, record] : fixer.inserted) {
    edits += static_cast<std::size_t>(llvm::count_if(
        record, [](const Inserted &each) { return !each.rest; }));
    if (!record.empty())
      files.insert(file);
  }
  if (fixer.bounds) {
    // What is left: a choice, a likely bound not asked for or withdrawn,
    // or no proposal.
    llvm::outs() << "weavec: fix: " << counted(edits, "edit") << " in "
                 << counted(files.size(), "file") << "; "
                 << counted(foundBefore, "bound") << " found before, "
                 << fixer.foundBounds().size() << " after; "
                 << counted(before, "error") << " before, " << after.size()
                 << " after\n";
  } else {
    llvm::outs() << "weavec: fix: " << counted(edits, "edit") << " in "
                 << counted(files.size(), "file") << "; "
                 << counted(before, "error") << " before, " << after.size()
                 << " after";
    if (!after.empty())
      llvm::outs() << ": " << choice << " with a choice or a withdrawn fix, "
                   << none << " with no fix";
    llvm::outs() << '\n';
    // The number is no measure of the work: say so where it looks like harm.
    if (after.size() > before)
      llvm::outs() << "weavec: fix: there are more errors because the rules "
                      "now know who owns what, and follow it into the code "
                      "that uses it\n";
  }
  llvm::outs() << "weavec: fix: ";
  const std::string audit =
      "'weavec audit " + shownPath(fixer.work) + "/ledger'";
  if (!fixer.warned.empty() && !fixer.bounds)
    llvm::outs() << counted(fixer.warned.size(), "error")
                 << " with a name of Clang's, such as '-Wformat-nonliteral', "
                 << (fixer.warned.size() == 1 ? "is" : "are")
                 << " left too: 'weavec check' prints them; ";
  else if (after.empty() && !fixer.bounds && fixer.unread.empty())
    llvm::outs() << "nothing is left; ";
  else if (after.empty() && !fixer.bounds)
    llvm::outs() << "nothing is left in the files that compile, and "
                 << counted(fixer.unread.size(), "file")
                 << (fixer.unread.size() == 1 ? " does" : " do") << " not; ";
  else if (paths.empty() && !fixer.bounds)
    llvm::outs() << "'weavec check' prints what is left, and " << audit
                 << " sorts it by the decision it needs; ";
  else
    llvm::outs() << audit << " prints what is left; ";
  llvm::outs() << shownPath(log) << " is the log\n";
  return leave(0);
}

} // namespace weavec::frontend

//===- Check.cpp - weavec check -------------------------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0059 §2 to §7. Each unit of the project is compiled with
// -fsyntax-only and -fweavec-check, which writes its errors to a ledger
// instead of printing them; a unit nothing of which changed is read from
// the cache. What the units say is then merged: an error that several
// units reach is one, and the errors of one cause are printed as one, with
// the places it is at.
//
//===----------------------------------------------------------------------===//

#include "weavec/Config/Version.h"
#include "weavec/Frontend/Command.h"
#include "weavec/Frontend/Definitions.h"
#include "weavec/Frontend/EnforcementLedger.h"
#include "weavec/Frontend/Project.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Parallel.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Support/xxhash.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace weavec::frontend {

namespace fs = llvm::sys::fs;

namespace {

/// How the check is asked for.
struct CheckOptions {
  ProjectQuery query;
  bool json = false;
  bool warnings = false;
  bool asBuilt = false;
  bool cache = true;
  bool denyExempt = false;
  std::vector<std::string> allowExempt;
  unsigned limit = 30;
  unsigned jobs = defaultJobs();
};

/// The level of what fails a check; the other is `warning`.
constexpr llvm::StringLiteral ErrorLevel = "error";

/// Something found, once, wherever it was reached from.
struct Finding {
  /// `error` or `warning`; an error of the language has no rule.
  std::string level = ErrorLevel.str();
  std::string rule;
  std::string option;
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  std::string message;
  std::string function;
  std::vector<std::string> subjects;
  std::vector<RuleNote> notes;
  std::vector<RuleFix> fixes;
  /// Of a cause: its other places.
  std::vector<Finding> also;
};

/// Text a file holds, read once.
class Sources {
public:
  /// Null when the file cannot be read.
  const std::string *text(const std::string &file) {
    const auto [at, added] = texts.try_emplace(file);
    if (added)
      if (auto buffer = llvm::MemoryBuffer::getFile(file))
        at->second = (*buffer)->getBuffer().str();
    return at->second ? &*at->second : nullptr;
  }
  std::string hash(const std::string &file) {
    const auto [at, added] = hashes.try_emplace(file);
    if (added)
      if (const std::string *contents = text(file))
        at->second = llvm::utohexstr(llvm::xxh3_64bits(*contents));
    return at->second;
  }
  /// The line `line` (from 1) of `file`, without its end.
  std::optional<llvm::StringRef> line(const std::string &file, unsigned line) {
    const std::string *contents = text(file);
    if (contents == nullptr || line == 0)
      return std::nullopt;
    llvm::StringRef rest(*contents);
    for (unsigned i = 1; i < line && !rest.empty(); ++i)
      rest = rest.split('\n').second;
    if (rest.empty())
      return std::nullopt;
    return rest.split('\n').first.rtrim('\r');
  }
  /// The line and the column (from 1) of an offset.
  std::pair<unsigned, unsigned> place(const std::string &file,
                                      unsigned offset) {
    const std::string *contents = text(file);
    if (contents == nullptr || offset > contents->size())
      return {0, 0};
    const llvm::StringRef before =
        llvm::StringRef(*contents).take_front(offset);
    const std::size_t start = before.rfind('\n');
    return {static_cast<unsigned>(before.count('\n')) + 1,
            static_cast<unsigned>(start == llvm::StringRef::npos
                                      ? before.size()
                                      : before.size() - start - 1) +
                1};
  }

private:
  llvm::StringMap<std::optional<std::string>> texts;
  llvm::StringMap<std::string> hashes;
};

/// A unit and what its check said.
struct Checked {
  const ProjectUnit *unit = nullptr;
  std::string key;
  std::string ledger;
  std::string log;
  LedgerUnit found;
  bool read = false;
  bool cached = false;
};

/// The check.
class Check {
public:
  Check(CheckOptions options, std::string executable)
      : options(std::move(options)), executable(std::move(executable)) {}

  int run();

private:
  CheckOptions options;
  std::string executable;
  Project project;
  std::vector<Checked> units;
  Sources sources;
  /// Where the results are kept, or a temporary directory.
  std::string store;
  bool kept = false;
  std::vector<Finding> causes;
  unsigned errors = 0;
  unsigned fixable = 0;
  std::set<std::string> files;
  std::set<std::string> failed;
  std::size_t ran = 0;
  /// Code the rules do not check: once each, by its place.
  std::vector<Finding> exempt;
  /// Amendment 14: the functions that end the program and do not say so,
  /// with their places.
  std::map<std::string, std::string> neverReturn;
  /// Of those, the functions nothing makes safe (`--as-built`).
  std::size_t unmarked = 0;
  std::chrono::steady_clock::time_point started =
      std::chrono::steady_clock::now();

  void openStore();
  std::vector<std::string> arguments(const ProjectUnit &unit) const;
  std::string keyOf(const ProjectUnit &unit,
                    llvm::ArrayRef<std::string> arguments) const;
  bool unchanged(const LedgerUnit &unit);
  bool compile(std::string &error);
  void selectHeaders();
  std::vector<Finding> findings();
  void linkErrors(std::vector<Finding> &all);
  void findExempt();
  void doubtResults(std::vector<Finding> &all) const;
  void merge(std::vector<Finding> all);
  void printText();
  void printPlace(llvm::StringRef level, const std::string &file, unsigned line,
                  unsigned column, llvm::StringRef message, bool snippet);
  void printJson();
  [[nodiscard]] double seconds() const {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                         started)
        .count();
  }
};

} // namespace

//===----------------------------------------------------------------------===//
// Compiling the units (§2, §5)
//===----------------------------------------------------------------------===//

void Check::openStore() {
  if (options.cache)
    store = cacheDirectory("check-" WEAVEC_VERSION_STRING);
  kept = !store.empty();
  if (kept)
    return;
  llvm::SmallString<256> directory;
  if (!fs::createUniqueDirectory("weavec-check", directory))
    store = directory.str().str();
}

std::vector<std::string> Check::arguments(const ProjectUnit &unit) const {
  std::vector<std::string> list;
  if (unit.cxx)
    list.emplace_back("--driver-mode=g++");
  for (const std::string &flag : unit.flags)
    if (!llvm::StringRef(flag).starts_with("--driver-mode="))
      list.push_back(flag);
  list.insert(list.end(), {"-fsyntax-only", "-ferror-limit=0", "-fweavec-check",
                           "-fno-weavec-safe-survey", "-fno-weavec-summary"});
  if (!options.asBuilt)
    list.emplace_back("-fweavec-safe");
  return list;
}

/// §5: what a result rests on besides the files it read.
std::string Check::keyOf(const ProjectUnit &unit,
                         llvm::ArrayRef<std::string> arguments) const {
  static const std::string Compiler = [this] {
    fs::file_status status;
    std::ignore = fs::status(executable, status);
    std::string id =
        executable + '\n' + std::to_string(status.getSize()) + '\n' +
        std::to_string(
            status.getLastModificationTime().time_since_epoch().count());
    for (const char *name : {"CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH",
                             "SDKROOT", "CCC_OVERRIDE_OPTIONS"})
      if (const char *value = std::getenv(name))
        id += std::string("\n") + name + "=" + value;
    return id;
  }();
  std::string text = Compiler + '\n' + unit.directory + '\n' + unit.source;
  for (const std::string &argument : arguments)
    text += '\0' + argument;
  const auto [high, low] = [&] {
    const llvm::XXH128_hash_t hash =
        llvm::xxh3_128bits(llvm::arrayRefFromStringRef<std::uint8_t>(text));
    return std::pair(hash.high64, hash.low64);
  }();
  return llvm::utohexstr(high, /*LowerCase=*/true, 16) +
         llvm::utohexstr(low, /*LowerCase=*/true, 16);
}

/// Whether every file the unit read is as it was, and its result says all
/// there is: one that stopped at an error of the language may read other
/// files the next time (a header that is there now).
bool Check::unchanged(const LedgerUnit &unit) {
  if (unit.files.empty() ||
      llvm::any_of(unit.diagnostics, [](const CompileDiagnostic &each) {
        return each.level == ErrorLevel;
      }))
    return false;
  for (const ReadFile &file : unit.files)
    if (sources.hash(file.path) != file.hash)
      return false;
  static std::map<std::string, std::pair<std::uint64_t, std::int64_t>> known;
  for (const SystemFile &file : unit.system) {
    const auto [at, added] = known.try_emplace(file.path);
    if (added) {
      fs::file_status status;
      if (!fs::status(file.path, status))
        at->second = {status.getSize(),
                      std::chrono::duration_cast<std::chrono::nanoseconds>(
                          status.getLastModificationTime().time_since_epoch())
                          .count()};
    }
    if (at->second != std::pair(file.size, file.changed))
      return false;
  }
  return true;
}

/// Removes results no check has used for a month.
static void prune(const std::string &store) {
  const auto now = std::chrono::system_clock::now();
  std::error_code error;
  for (fs::directory_iterator at(store, error), end; !error && at != end;
       at.increment(error)) {
    fs::file_status status;
    if (!fs::status(at->path(), status) &&
        now - status.getLastModificationTime() > std::chrono::hours(24 * 30))
      std::ignore = fs::remove(at->path());
  }
}

bool Check::compile(std::string &error) {
  openStore();
  if (store.empty()) {
    error = "cannot make a directory for the results";
    return false;
  }
  std::vector<std::vector<std::string>> lists;
  for (const ProjectUnit &unit : project.units) {
    if (unit.foreign)
      continue;
    lists.push_back(arguments(unit));
    Checked each;
    each.unit = &unit;
    each.key = store + "/" + keyOf(unit, lists.back());
    units.push_back(std::move(each));
  }
  if (kept)
    llvm::parallelFor(0, units.size(), [&](std::size_t i) {
      std::vector<LedgerUnit> list;
      std::string none;
      if (fs::exists(units[i].key + ".json") &&
          readLedger(units[i].key + ".json", list, none) && list.size() == 1) {
        units[i].found = std::move(list.front());
        units[i].read = true;
      }
    });
  if (!project.headers.empty())
    selectHeaders();
  const std::string own = std::to_string(llvm::sys::Process::getProcessId());
  std::vector<CompilerRun> runs;
  for (std::size_t i = 0; i < units.size(); ++i) {
    Checked &each = units[i];
    if (each.unit == nullptr)
      continue;
    if (each.read && unchanged(each.found)) {
      each.cached = true;
      // (Used now: `prune` keeps it.)
      int file = -1;
      if (!fs::openFileForWrite(each.key + ".json", file, fs::CD_OpenExisting,
                                fs::OF_Append)) {
        std::ignore = fs::setLastAccessAndModificationTime(
            file, std::chrono::system_clock::now());
        std::ignore = llvm::sys::Process::SafelyCloseFileDescriptor(file);
      }
      continue;
    }
    each.read = false;
    each.ledger = each.key + "." + own + "." + std::to_string(i) + ".tmp";
    each.log = each.ledger + ".log";
    std::vector<std::string> list = std::move(lists[i]);
    list.push_back("-fweavec-ledger=" + each.ledger);
    list.push_back(each.unit->source);
    runs.push_back({.directory = each.unit->directory,
                    .arguments = std::move(list),
                    .log = each.log});
  }
  llvm::erase_if(units,
                 [](const Checked &each) { return each.unit == nullptr; });
  ran = runs.size();
  if (!runCompilers(executable, runs, options.jobs, error))
    return false;
  for (Checked &each : units) {
    if (each.cached)
      continue;
    std::vector<LedgerUnit> list;
    std::string none;
    if (fs::exists(each.ledger) && readLedger(each.ledger, list, none) &&
        list.size() == 1) {
      each.found = std::move(list.front());
      each.read = true;
      std::ignore = fs::rename(each.ledger, each.key + ".json");
    } else {
      // The driver refused the command, or the compiler stopped: what it
      // printed first is the unit's error.
      each.found = LedgerUnit();
      CompileDiagnostic refused;
      refused.level = ErrorLevel.str();
      refused.message = "the compiler did not run on this file";
      if (auto log = llvm::MemoryBuffer::getFile(each.log))
        for (const llvm::StringRef line :
             llvm::split((*log)->getBuffer(), '\n'))
          if (const std::size_t at = line.find("error: ");
              at != llvm::StringRef::npos &&
              !line.take_front(at).contains(" | ")) {
            refused.message = line.drop_front(at + 7).str();
            break;
          }
      refused.file = each.unit->source;
      each.found.diagnostics.push_back(std::move(refused));
      std::ignore = fs::remove(each.ledger);
    }
    std::ignore = fs::remove(each.log);
  }
  if (kept)
    prune(store);
  else
    std::ignore = fs::remove_directories(store);
  return true;
}

/// §2: the units that read one of the headers named, when each unit's last
/// result says what it reads; else all of them.
void Check::selectHeaders() {
  if (llvm::any_of(units, [](const Checked &each) {
        return !each.read || each.found.files.empty();
      }))
    return;
  std::set<std::string> wanted;
  for (const std::string &header : project.headers) {
    llvm::SmallString<256> real;
    wanted.insert(fs::real_path(header, real) ? header : real.str().str());
  }
  bool any = false;
  std::vector<bool> reads;
  for (const Checked &each : units) {
    reads.push_back(llvm::any_of(each.found.files, [&](const ReadFile &file) {
      return wanted.contains(file.path);
    }));
    any |= reads.back();
  }
  if (!any)
    return;
  for (std::size_t i = 0; i < units.size(); ++i)
    if (!reads[i])
      units[i].unit = nullptr;
}

//===----------------------------------------------------------------------===//
// What the units say, merged (§3, §6, §7)
//===----------------------------------------------------------------------===//

/// A place as a ledger's record writes it: `<file>:<line>:<column>`.
static void readPlace(llvm::StringRef text, llvm::StringRef directory,
                      RuleNote &note) {
  auto [rest, last] = text.rsplit(':');
  auto [file, line] = rest.rsplit(':');
  if (line.empty() || line.getAsInteger(10, note.line)) {
    // (`<file>:<line>`.)
    file = rest;
    if (last.getAsInteger(10, note.line))
      return;
  } else if (last.getAsInteger(10, note.column)) {
    return;
  }
  note.file = absoluteFrom(file, directory);
}

std::vector<Finding> Check::findings() {
  std::vector<Finding> all;
  // (One error for each rule at a place: what a second message there says is
  // the first one's trouble again, of an inner call or another instance.)
  std::set<
      std::tuple<std::string, unsigned, unsigned, std::string, std::string>>
      seen;
  const auto add = [&](Finding finding) {
    if (seen.emplace(finding.file, finding.line, finding.column, finding.rule,
                     finding.rule.empty() ? finding.message : "")
            .second)
      all.push_back(std::move(finding));
  };
  for (const Checked &each : units) {
    // (A diagnostic's path has its links resolved.)
    llvm::SmallString<256> real;
    files.insert(fs::real_path(each.unit->source, real) ? each.unit->source
                                                        : real.str().str());
    for (const CompileDiagnostic &said : each.found.diagnostics) {
      if (said.option == "missing-noreturn") {
        const llvm::StringRef name =
            llvm::StringRef(said.message).split('\'').second.split('\'').first;
        neverReturn.try_emplace(name.str(), shownPath(said.file) + ":" +
                                                std::to_string(said.line));
      }
      if (said.level != ErrorLevel && !options.warnings)
        continue;
      Finding finding;
      finding.level = said.level;
      finding.option = said.option;
      finding.file = said.file.empty() ? each.unit->source : said.file;
      finding.line = said.line;
      finding.column = said.column;
      finding.message = said.message;
      finding.notes = said.notes;
      if (!said.edits.empty()) {
        RuleFix fix;
        fix.level = "hint";
        fix.edits = said.edits;
        finding.fixes.push_back(std::move(fix));
      }
      add(std::move(finding));
    }
    for (const RuleError &error : each.found.errors) {
      if (error.surveyed)
        continue;
      Finding finding;
      finding.rule = error.rule;
      finding.file = error.file;
      finding.line = error.line;
      finding.column = error.column;
      finding.message = error.message;
      finding.function = error.owner;
      finding.subjects = error.subjects;
      finding.notes = error.notes;
      finding.fixes = error.fixes;
      add(std::move(finding));
    }
  }
  return all;
}

/// §6: what a link of the units would say.
void Check::linkErrors(std::vector<Finding> &all) {
  // The units of one target, as far as the build says: two programs may
  // each have a `struct options` of their own.
  using Records = std::vector<std::pair<std::string, llvm::StringRef>>;
  std::map<std::string, Records> targets;
  std::map<std::string, unsigned> mains;
  // The targets that define each function.
  std::map<std::string, std::set<std::string>> definers;
  // In a target with several programs (the files of a command line): the units
  // with a `main`, and those that define each function.
  std::map<std::string, std::vector<std::size_t>> programs;
  std::map<std::string, std::set<std::size_t>> definedIn;
  Records records;
  std::map<std::string, std::string> directories;
  bool compiled = true;
  llvm::StringSet<> defined;
  for (const Checked &each : units) {
    // (A unit that does not compile says too little of what it defines. One
    // whose errors are warnings made errors says it all.)
    if (!each.read ||
        llvm::any_of(each.found.diagnostics, [](const CompileDiagnostic &said) {
          return said.level == ErrorLevel && said.option.empty();
        })) {
      compiled = false;
      continue;
    }
    const std::string name = shownPath(each.unit->source);
    records.emplace_back(name, each.found.definitions);
    targets[each.unit->target].push_back(records.back());
    directories[name] = each.unit->directory;
    const std::size_t index = targets[each.unit->target].size() - 1;
    for (const LedgerFunction &function : each.found.functions) {
      defined.insert(function.function);
      definers[function.function].insert(each.unit->target);
      definedIn[each.unit->target + '\n' + function.function].insert(index);
      if (function.function == "main") {
        ++mains[each.unit->target];
        programs[each.unit->target].push_back(index);
      }
    }
    for (const std::string &symbol : each.found.defines) {
      defined.insert(symbol);
      definers[symbol].insert(each.unit->target);
      definedIn[each.unit->target + '\n' + symbol].insert(index);
    }
  }
  std::vector<LinkError> found;
  // (A target is linked with the libraries that define what it uses, and
  // with what those use: the build says nothing of it. Of a function that two
  // libraries define, neither is known to be the one.)
  const auto linked = [&](const std::string &target, const Records &own) {
    std::set<std::string> with = {target};
    std::vector<std::string> left = {target};
    Records all;
    while (!left.empty()) {
      const Records &list = left.back() == target ? own : targets[left.back()];
      left.pop_back();
      for (const auto &each : list) {
        all.push_back(each);
        for (const std::string &symbol : sharedFunctions(each.second)) {
          const auto definer = definers.find(symbol);
          if (definer == definers.end() || definer->second.size() != 1)
            continue;
          const std::string &library = *definer->second.begin();
          if (mains[library] == 0 && with.insert(library).second)
            left.push_back(library);
        }
      }
    }
    return all;
  };
  // (The files of a program: that of its `main`, and those that define what
  // they use, if only one does.)
  const auto program = [&](const std::string &target, std::size_t start) {
    const Records &list = targets[target];
    std::set<std::size_t> with = {start};
    std::vector<std::size_t> left = {start};
    Records all;
    const std::string prefix = target + '\n';
    while (!left.empty()) {
      const auto &each = list[left.back()];
      left.pop_back();
      all.push_back(each);
      for (const std::string &symbol : sharedFunctions(each.second))
        if (const auto definer =
                definedIn.find(llvm::Twine(prefix).concat(symbol).str());
            definer != definedIn.end() && definer->second.size() == 1 &&
            with.insert(*definer->second.begin()).second)
          left.push_back(*definer->second.begin());
    }
    return all;
  };
  std::set<std::string> said;
  const auto compare = [&](const std::string &target, const Records &own) {
    for (LinkError &error : disagreements(linked(target, own))) {
      // (Each program that uses a library finds what the library says.)
      std::string key = error.message;
      for (const LinkError::Note &note : error.notes)
        key += '\n' + note.place;
      if (said.insert(std::move(key)).second)
        found.push_back(std::move(error));
    }
  };
  for (const auto &[target, list] : targets)
    if (mains[target] <= 1)
      compare(target, list);
    else
      for (const std::size_t start : programs[target])
        compare(target, program(target, start));
  if (project.whole && compiled &&
      llvm::none_of(project.units,
                    [](const ProjectUnit &unit) { return unit.foreign; }))
    llvm::append_range(found, undefinedUses(records, [&](llvm::StringRef symbol,
                                                         llvm::StringRef name) {
                         return defined.contains(symbol) ||
                                defined.contains(name);
                       }));
  for (const LinkError &error : found) {
    Finding finding;
    finding.rule = error.rule;
    finding.message = error.message;
    for (const LinkError::Note &note : error.notes) {
      RuleNote each;
      each.message = note.message;
      if (!note.place.empty())
        readPlace(note.place, directories[note.input], each);
      finding.notes.push_back(std::move(each));
    }
    // The error is where its first note is.
    if (!finding.notes.empty() && !finding.notes.front().file.empty()) {
      finding.file = finding.notes.front().file;
      finding.line = finding.notes.front().line;
      finding.column = finding.notes.front().column;
      // (At a link it is all that says where the call is.)
      llvm::StringRef call = finding.notes.front().message;
      if (call.consume_front("called here, in '")) {
        finding.function = call.drop_back().str();
        finding.notes.erase(finding.notes.begin());
      }
    }
    all.push_back(std::move(finding));
  }
}

/// §7: the code the rules do not check.
void Check::findExempt() {
  std::set<std::tuple<std::string, unsigned, std::string>> seen;
  const auto add = [&](const std::string &file, unsigned line, unsigned column,
                       const std::string &name, const std::string &message,
                       bool contract = false) {
    const bool allowed =
        llvm::any_of(options.allowExempt, [&](const std::string &prefix) {
          return file == prefix ||
                 llvm::StringRef(file).starts_with(prefix + "/");
        });
    if (allowed || !seen.emplace(file, line, name).second)
      return false;
    Finding finding;
    finding.rule = "exempt";
    finding.file = file;
    finding.line = line;
    finding.column = column;
    finding.function = name;
    finding.message = message;
    RuleNote note;
    note.message = (contract ? "compile its library with WeaveC, which needs "
                               "no contract; or, if the contract is right"
                             : "write it as safe code; or, if it cannot be") +
                   std::string(", allow it with --allow-exempt=") +
                   shownPath(file);
    finding.notes.push_back(std::move(note));
    exempt.push_back(std::move(finding));
    return true;
  };
  for (const ProjectUnit &unit : project.units)
    if (unit.foreign)
      add(unit.source, 0, 0, "",
          "this file is not compiled by WeaveC (-fno-weavec)");
  for (const Checked &each : units) {
    for (const LedgerFunction &function : each.found.functions) {
      if (function.tier == "safe")
        continue;
      std::string why;
      if (function.tier == "unsafe")
        why = "WEAVEC_UNSAFE";
      else if (function.tier == "unsettled")
        why = "too large for the ownership rules to finish";
      else if (!options.asBuilt || each.unit->safe)
        why = "WEAVEC_GUARDED";
      const bool marked = !why.empty();
      if (add(function.file, function.line, 0, function.function,
              "'" + function.function + "' is exempt from the rules (" +
                  (marked ? why : "not marked safe") + ")") &&
          !marked)
        ++unmarked;
    }
    for (const ForeignFunction &function : each.found.foreign)
      if (function.contract == "declared")
        add(absoluteFrom(function.file, each.unit->directory), function.line,
            function.column, function.function,
            "the contract of '" + function.function +
                "' is not checked (WEAVEC_FOREIGN)",
            /*contract=*/true);
  }
}

/// What makes two errors one: empty for an error that is alone.
static std::string causeOf(const Finding &finding) {
  if (finding.rule.empty()) {
    // One name that is not declared, however often it is used.
    const llvm::StringRef message = finding.message;
    if (message.contains('\'') && !message.starts_with("expected"))
      return "|" + finding.level + "|" + finding.message;
    return {};
  }
  if (finding.rule == "exempt" || finding.rule == "definition-mismatch" ||
      finding.rule == "foreign-call")
    return {};
  if (!finding.notes.empty()) {
    const RuleNote &note = finding.notes.front();
    if (note.line != 0 &&
        (note.file != finding.file || note.line != finding.line))
      return finding.rule + "|" + note.file + ":" + std::to_string(note.line) +
             ":" + std::to_string(note.column);
  }
  // A function that takes no lock is one cause, however many members it uses.
  if (finding.rule == "lock-held" && !finding.function.empty())
    return finding.rule + "|" + finding.file + "|" + finding.function;
  // A member of a union with no tag is one cause, however often it is read.
  if (finding.rule == "union-pointer" && finding.subjects.empty())
    return finding.rule + "|" + finding.message;
  if (!finding.subjects.empty())
    return finding.rule + "||" + finding.subjects.front();
  return {};
}

/// RFC 0061 amendment 86: a result that one file takes for an owner, and that
/// another only looks at, is a choice.
void Check::doubtResults(std::vector<Finding> &all) const {
  std::set<llvm::StringRef> looked;
  for (const Checked &each : units)
    for (const RuleFix &fix : each.found.evidence)
      if (llvm::StringRef fact = fix.fact;
          fix.level == "fact" && fact.consume_front("looked "))
        looked.insert(fact);
  for (Finding &each : all) {
    if (each.fixes.empty() ||
        llvm::none_of(each.fixes.front().rests, [&](llvm::StringRef fact) {
          return fact.consume_front("handed ") && looked.contains(fact);
        }))
      continue;
    RuleFix &fix = each.fixes.front();
    fix.level = "choice";
    fix.edits.clear();
    fix.text = "other callers of '" + fix.name +
               "' only look at what it returns: if the block is taken out of "
               "where '" +
               fix.name +
               "' found it here, let a function that returns 'WEAVEC_OWNED' "
               "do that";
    for (RuleNote &note : each.notes)
      if (llvm::StringRef(note.message).starts_with("fix (likely): "))
        note.message = "choice: " + fix.text;
  }
}

void Check::merge(std::vector<Finding> all) {
  doubtResults(all);
  // Errors of the language first, then a file others include before them,
  // then as they are written.
  const auto order = [&](const Finding &finding) {
    return std::tuple(finding.level != ErrorLevel, !finding.rule.empty(),
                      files.contains(finding.file),
                      llvm::StringRef(finding.file), finding.line,
                      finding.column);
  };
  std::ranges::stable_sort(all, [&](const Finding &a, const Finding &b) {
    return order(a) < order(b);
  });
  std::map<std::string, std::size_t> known;
  for (Finding &each : all) {
    if (each.level == ErrorLevel) {
      ++errors;
      failed.insert(each.file);
    }
    const std::string cause = causeOf(each);
    if (!cause.empty()) {
      const auto [at, added] = known.try_emplace(cause, causes.size());
      if (!added) {
        causes[at->second].also.push_back(std::move(each));
        continue;
      }
    }
    causes.push_back(std::move(each));
  }
  for (const Finding &cause : causes)
    if (!cause.fixes.empty() && (cause.fixes.front().level == "certain" ||
                                 cause.fixes.front().level == "likely"))
      ++fixable;
}

//===----------------------------------------------------------------------===//
// Printing (§3, §4)
//===----------------------------------------------------------------------===//

/// The notes printed under one error, at most.
static constexpr std::size_t MostNotes = 8;

/// The tag an error ends in.
static std::string tagOf(const Finding &finding) {
  if (!finding.rule.empty())
    return " [weavec-safe:" + finding.rule + "]";
  if (!finding.option.empty())
    return " [-W" + finding.option + "]";
  return {};
}

void Check::printPlace(llvm::StringRef level, const std::string &file,
                       unsigned line, unsigned column, llvm::StringRef message,
                       bool snippet) {
  llvm::raw_ostream &out = llvm::outs();
  const bool colors = out.is_displayed();
  if (!file.empty()) {
    out << shownPath(file) << ':';
    if (line != 0)
      out << line << ':';
    if (column != 0)
      out << column << ':';
    out << ' ';
  }
  if (colors) {
    llvm::raw_ostream::Colors color = llvm::raw_ostream::CYAN;
    if (level == ErrorLevel)
      color = llvm::raw_ostream::RED;
    else if (level == "warning")
      color = llvm::raw_ostream::MAGENTA;
    out.changeColor(color, /*Bold=*/true);
  }
  out << level << ": ";
  if (colors) {
    out.resetColor();
    if (level != "note")
      out.changeColor(llvm::raw_ostream::SAVEDCOLOR, /*Bold=*/true);
  }
  out << shownText(message) << '\n';
  if (colors)
    out.resetColor();
  if (!snippet)
    return;
  const std::optional<llvm::StringRef> source = sources.line(file, line);
  if (!source || source->trim().empty())
    return;
  out << llvm::format("%5u | ", line) << *source << '\n';
  if (column == 0 || column > source->size() + 1)
    return;
  out << "      | ";
  // (A tab stays one, so that the caret is under its column.)
  for (const char c : source->take_front(column - 1))
    out << (c == '\t' ? '\t' : ' ');
  out << "^\n";
}

void Check::printText() {
  llvm::raw_ostream &out = llvm::outs();
  std::size_t shown = 0;
  for (const Finding &cause : causes) {
    if (options.limit != 0 && shown == options.limit)
      break;
    ++shown;
    printPlace(cause.level, cause.file, cause.line, cause.column,
               cause.message + tagOf(cause), /*snippet=*/true);
    std::size_t notes = 0;
    std::size_t left = 0;
    std::pair<std::string, unsigned> last{cause.file, cause.line};
    for (const RuleNote &note : cause.notes) {
      // (Clang lists every template an operator might have been, and why it
      // is not; the candidates that come close say more.)
      if (notes == MostNotes ||
          (cause.notes.size() > MostNotes &&
           llvm::StringRef(note.message)
               .starts_with("candidate template ignored"))) {
        ++left;
        continue;
      }
      ++notes;
      // What to write, at the error itself, does not repeat where that is.
      if (note.file == cause.file && note.line == cause.line &&
          note.column == cause.column && last.first == cause.file &&
          last.second == cause.line) {
        printPlace("note", "", 0, 0, note.message, /*snippet=*/false);
        continue;
      }
      const std::pair<std::string, unsigned> at{note.file, note.line};
      printPlace("note", note.file, note.line, note.column, note.message,
                 /*snippet=*/at != last);
      if (!note.file.empty())
        last = at;
    }
    if (left != 0)
      out << "note: and " << counted(left, "more note")
          << " (--format=json has them)\n";
    if (!cause.also.empty()) {
      out << "note: also at";
      std::string file;
      for (const Finding &other : cause.also) {
        out << (file.empty() ? " " : ", ");
        if (other.file != file)
          out << shownPath(other.file) << ':';
        file = other.file;
        out << other.line << ':' << other.column;
      }
      out << '\n';
    }
    out << '\n';
  }
  if (shown != causes.size())
    out << "weavec: " << causes.size() - shown << " more causes (--limit=0 "
        << "prints all)\n";
  const auto reasons = static_cast<std::size_t>(llvm::count_if(
      causes, [](const Finding &each) { return each.level == ErrorLevel; }));
  out << "weavec: ";
  if (errors == 0)
    out << "no errors";
  else
    out << counted(errors, "error") << " from " << counted(reasons, "cause")
        << " in " << counted(failed.size(), "file");
  out << " (" << counted(units.size(), "compile") << " checked";
  if (const std::size_t reused = units.size() - ran; reused != 0)
    out << ", " << reused << " unchanged";
  out << llvm::format("; %.1f s)\n", seconds());
  if (fixable != 0)
    out << "weavec: 'weavec fix' can write " << fixable << " of them\n";
  if (const auto rule = llvm::find_if(causes,
                                      [](const Finding &each) {
                                        return !each.rule.empty() &&
                                               each.rule != "exempt";
                                      });
      rule != causes.end())
    out << "weavec: 'weavec explain " << rule->rule
        << (!llvm::StringRef(rule->file).ends_with(".c") &&
                    llvm::any_of(
                        units,
                        [](const Checked &each) { return each.unit->cxx; })
                ? " c++"
                : "")
        << "' has the rule and examples\n";
}

static llvm::json::Object placeJson(const std::string &file, unsigned line,
                                    unsigned column) {
  llvm::json::Object object;
  if (!file.empty())
    object["file"] = shownPath(file);
  if (line != 0)
    object["line"] = line;
  if (column != 0)
    object["column"] = column;
  return object;
}

void Check::printJson() {
  llvm::raw_ostream &out = llvm::outs();
  std::size_t shown = 0;
  for (const Finding &cause : causes) {
    if (options.limit != 0 && shown == options.limit)
      break;
    ++shown;
    llvm::json::Object object = placeJson(cause.file, cause.line, cause.column);
    object["kind"] = cause.level;
    object["rule"] =
        cause.rule.empty() ? llvm::json::Value(nullptr) : cause.rule;
    if (!cause.option.empty())
      object["option"] = "-W" + cause.option;
    object["message"] = shownText(cause.message);
    if (!cause.function.empty())
      object["function"] = cause.function;
    llvm::json::Array notes;
    for (const RuleNote &note : cause.notes) {
      llvm::json::Object each = placeJson(note.file, note.line, note.column);
      each["message"] = shownText(note.message);
      notes.push_back(std::move(each));
    }
    object["notes"] = std::move(notes);
    llvm::json::Array fixes;
    for (const RuleFix &fix : cause.fixes) {
      llvm::json::Array edits;
      for (const FixEdit &edit : fix.edits) {
        const auto [line, column] = sources.place(edit.file, edit.offset);
        llvm::json::Object each = placeJson(edit.file, line, column);
        each["offset"] = edit.offset;
        each["remove"] = edit.removed;
        each["insert"] = edit.text;
        edits.push_back(std::move(each));
      }
      llvm::json::Object each{{.K = "level", .V = fix.level},
                              {.K = "edits", .V = std::move(edits)}};
      if (!fix.text.empty())
        each["text"] = fix.text;
      if (!fix.evidence.empty())
        each["evidence"] = fix.evidence;
      fixes.push_back(std::move(each));
    }
    object["fixes"] = std::move(fixes);
    llvm::json::Array also;
    for (const Finding &other : cause.also) {
      llvm::json::Object each = placeJson(other.file, other.line, other.column);
      if (other.message != cause.message)
        each["message"] = shownText(other.message);
      also.push_back(std::move(each));
    }
    object["also"] = std::move(also);
    out << llvm::json::Value(std::move(object)) << '\n';
  }
  const auto names = [](const std::vector<std::string> &paths) {
    llvm::json::Array list;
    for (const std::string &each : paths)
      list.push_back(shownPath(each));
    return list;
  };
  llvm::json::Array ending;
  for (const auto &[name, place] : neverReturn)
    ending.push_back(name);
  llvm::json::Object summary{
      {.K = "kind", .V = "summary"},
      {.K = "schema", .V = 1},
      {.K = "errors", .V = errors},
      {.K = "causes", .V = static_cast<std::int64_t>(causes.size())},
      {.K = "shown", .V = static_cast<std::int64_t>(shown)},
      {.K = "fixable", .V = fixable},
      {.K = "files", .V = static_cast<std::int64_t>(files.size())},
      {.K = "failed", .V = static_cast<std::int64_t>(failed.size())},
      {.K = "checked", .V = static_cast<std::int64_t>(ran)},
      {.K = "cached", .V = static_cast<std::int64_t>(units.size() - ran)},
      {.K = "exempt", .V = static_cast<std::int64_t>(exempt.size())},
      {.K = "neverReturn", .V = std::move(ending)},
      {.K = "unlisted", .V = names(project.unlisted)},
      {.K = "missing", .V = names(project.missing)},
      {.K = "milliseconds",
       .V = static_cast<std::int64_t>(std::llround(seconds() * 1000))}};
  out << llvm::json::Value(std::move(summary)) << '\n';
}

/// A list for a line: its first few, and how many more.
static std::string firstOf(const std::vector<std::string> &names) {
  constexpr std::size_t Most = 5;
  std::string text;
  for (std::size_t i = 0; i < std::min(names.size(), Most); ++i)
    text += (i == 0 ? "" : ", ") + names[i];
  if (names.size() > Most)
    text += " and " + std::to_string(names.size() - Most) + " more";
  return text;
}

static std::string listed(const std::vector<std::string> &paths) {
  std::vector<std::string> shown;
  shown.reserve(paths.size());
  for (const std::string &each : paths)
    shown.push_back(shownPath(each));
  return firstOf(shown);
}

int Check::run() {
  std::string error;
  if (!findProject(options.query, project, error)) {
    llvm::errs() << "weavec: check: " << error << '\n';
    return 2;
  }
  if (project.units.empty()) {
    llvm::errs() << "weavec: check: '" << shownPath(project.database)
                 << "' has no C or C++ source\n";
    return 2;
  }
  if (!compile(error)) {
    llvm::errs() << "weavec: check: " << error << '\n';
    return 2;
  }
  std::vector<Finding> all = findings();
  linkErrors(all);
  findExempt();
  if (options.denyExempt)
    all.insert(all.end(), exempt.begin(), exempt.end());
  merge(std::move(all));
  // (A build that WeaveC does not compile says nothing of the program.)
  const bool nothing = units.empty() && !project.units.empty();
  if (options.json) {
    printJson();
    return errors == 0 && !nothing ? 0 : 1;
  }
  printText();
  llvm::raw_ostream &out = llvm::outs();
  // The rules follow a call that does not return into the code after it, in
  // any file but the one that defines the function.
  std::erase_if(neverReturn, [&](const auto &function) {
    const llvm::StringRef file =
        llvm::StringRef(function.second).rsplit(':').first;
    return llvm::none_of(causes, [&](const Finding &each) {
      return llvm::StringRef(each.rule).starts_with("owner-") &&
             shownPath(each.file) != file;
    });
  });
  if (!neverReturn.empty()) {
    const bool one = neverReturn.size() == 1;
    std::vector<std::string> names;
    names.reserve(neverReturn.size());
    for (const auto &[name, place] : neverReturn)
      names.push_back(llvm::formatv("'{0}' ({1})", name, place).str());
    out << "weavec: " << firstOf(names) << (one ? " ends" : " end")
        << " the program and " << (one ? "is" : "are")
        << " not declared '_Noreturn', so the rules go on to the code after a "
           "call in another file ('weavec fix' declares it)\n";
  }
  if (!options.denyExempt && unmarked != 0)
    out << "weavec: the build does not make " << counted(unmarked, "function")
        << " safe, and nothing checked them (--deny-exempt lists them)\n";
  if (const std::size_t marked = exempt.size() - unmarked;
      !options.denyExempt && marked != 0)
    out << "weavec: " << marked
        << (marked == 1 ? " declaration is" : " declarations are")
        << " exempt from the rules (--deny-exempt lists them)\n";
  if (nothing)
    out << "weavec: nothing was checked: every compile of "
        << shownPath(project.database)
        << " says -fno-weavec (name another build with '-p <dir>')\n";
  else if (!project.others.empty())
    out << "weavec: checked with the flags of " << shownPath(project.database)
        << ", and not of " << listed(project.others)
        << " (name another build with '-p <dir>')\n";
  if (!project.newer.empty())
    out << "weavec: changed since the build was configured, so what it adds "
           "is not seen (configure the build again?): "
        << listed(project.newer) << '\n';
  if (!project.guessed.empty())
    out << "weavec: " << shownPath(project.database) << " does not have "
        << listed(project.guessed)
        << ": checked with the flags of the source nearest to it\n";
  if (!project.unlisted.empty())
    out << "weavec: not checked, because no compile command has them "
           "(configure the build again?): "
        << listed(project.unlisted) << '\n';
  if (!project.missing.empty())
    out << "weavec: not checked, because they are gone: "
        << listed(project.missing) << '\n';
  if (project.database.empty() && !options.query.flagsGiven)
    out << "weavec: there is no compile_commands.json: checked with no flags "
           "(give them after '--')\n";
  std::size_t guarded = 0;
  for (const Checked &each : units)
    guarded += !each.unit->safe && !each.found.safeFile ? 1 : 0;
  if (!project.database.empty() && !options.asBuilt && guarded != 0)
    out << "weavec: the build does not compile " << guarded << " of "
        << counted(units.size(), "file")
        << " as safe: add -fweavec-safe to its flags, or WEAVEC_SAFE_FILE to "
           "the files\n";
  return errors == 0 && !nothing ? 0 : 1;
}

static constexpr llvm::StringLiteral CheckHelp =
    R"(weavec check [options] [<path>...] [-- <flags>...]

Checks the project against the rules of Safe C and Safe C++ without building
it: every source of its compile_commands.json, found in this directory, a
parent or a build directory of either, or the sources, directories and
headers named. Each is compiled with its own flags and -fweavec-safe.
Prints each cause once, and exits with 0 if there is no error, 1 if there is
one, and 2 if the check could not be made.

  -p <path>              the compile database, or its directory
  -- <flags>             no database: compile the paths with these flags
  --format=json          one JSON object a line: each cause, then a summary
  --limit=<n>            print at most n causes (30; 0 for all)
  --warnings             print the compiler's warnings too
  --as-built             check only what the build compiles as safe
  --deny-exempt          make each WEAVEC_GUARDED, WEAVEC_UNSAFE and
                         WEAVEC_FOREIGN an error
  --allow-exempt=<path>  but not in this file or directory
  --no-cache             check every file again
  -j<n>                  compile n files at once
)";

int runCheck(llvm::ArrayRef<const char *> operands,
             const std::string &executable) {
  CheckOptions options;
  for (std::size_t i = 0; i < operands.size(); ++i) {
    const llvm::StringRef arg = operands[i];
    llvm::StringRef value = arg;
    const auto wrong = [&](llvm::StringRef what) {
      llvm::errs() << "weavec: check: " << what << " '" << arg
                   << "' ('weavec check --help' lists the options)\n";
      return 2;
    };
    if (arg == "--") {
      options.query.flagsGiven = true;
      for (++i; i < operands.size(); ++i)
        options.query.flags.emplace_back(operands[i]);
    } else if (arg == "--help" || arg == "-h") {
      llvm::outs() << CheckHelp;
      return 0;
    } else if (arg == "--format=json" || arg == "--format=text") {
      options.json = arg == "--format=json";
    } else if (arg == "--warnings") {
      options.warnings = true;
    } else if (arg == "--as-built") {
      options.asBuilt = true;
    } else if (arg == "--no-cache") {
      options.cache = false;
    } else if (arg == "--deny-exempt") {
      options.denyExempt = true;
    } else if (value.consume_front("--allow-exempt=")) {
      options.denyExempt = true;
      options.allowExempt.push_back(absoluteFrom(value.rtrim('/')));
    } else if (value.consume_front("--limit=")) {
      if (value.getAsInteger(10, options.limit))
        return wrong("not a number:");
    } else if (arg == "-p") {
      if (++i == operands.size())
        return wrong("no path after");
      options.query.database = operands[i];
    } else if (arg.starts_with("-j")) {
      value = arg.drop_front(2);
      if (value.empty() && i + 1 < operands.size())
        value = operands[++i];
      if (value.getAsInteger(10, options.jobs) || options.jobs == 0)
        return wrong("not a number of jobs:");
    } else if (arg.starts_with("-p") && !arg.starts_with("--")) {
      options.query.database = arg.drop_front(2).ltrim('=').str();
    } else if (arg.starts_with("-")) {
      return wrong("unknown option");
    } else {
      options.query.paths.push_back(arg.str());
    }
  }
  if (options.query.flagsGiven && !options.query.database.empty()) {
    llvm::errs() << "weavec: check: '-p' and '--' are two ways to give the "
                    "flags: use one\n";
    return 2;
  }
  return Check(std::move(options), executable).run();
}

} // namespace weavec::frontend

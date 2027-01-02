//===- Project.cpp - The compiles of a project ----------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Project.h"

#include "clang/Driver/Types.h"
#include "clang/Options/Options.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Option/Arg.h"
#include "llvm/Option/ArgList.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace weavec::frontend {

namespace path = llvm::sys::path;
namespace fs = llvm::sys::fs;

//===----------------------------------------------------------------------===//
// Paths and files
//===----------------------------------------------------------------------===//

static std::string currentDirectory() {
  llvm::SmallString<256> here;
  std::ignore = fs::current_path(here);
  return here.str().str();
}

std::string absoluteFrom(llvm::StringRef name, llvm::StringRef base) {
  llvm::SmallString<256> full(name);
  if (!path::is_absolute(full)) {
    full = base.empty() ? llvm::StringRef(currentDirectory()) : base;
    path::append(full, name);
  }
  path::remove_dots(full, /*remove_dot_dot=*/true);
  return full.str().str();
}

/// Whether `inner` is `outer` or below it.
static bool isBelow(llvm::StringRef inner, llvm::StringRef outer) {
  outer = outer.rtrim('/');
  return inner == outer ||
         (inner.starts_with(outer) && inner.drop_front(outer.size())[0] == '/');
}

/// The current directory, as it is named and with its links resolved: a
/// diagnostic's path has them resolved.
static const std::array<std::string, 2> &here() {
  static const std::array<std::string, 2> Here = [] {
    std::string named = currentDirectory();
    llvm::SmallString<256> real;
    if (fs::real_path(named, real))
      real = named;
    return std::array{std::move(named), real.str().str()};
  }();
  return Here;
}

std::string shownPath(llvm::StringRef path) {
  for (const std::string &each : here())
    if (each != "/" && path != each && isBelow(path, each))
      return path.drop_front(each.size() + 1).str();
  return path.str();
}

std::string counted(std::size_t count, llvm::StringRef what) {
  return (count == 0 ? std::string("no") : std::to_string(count)) + " " +
         what.str() + (count == 1 ? "" : "s");
}

std::string shownText(llvm::StringRef text) {
  std::string shown = text.str();
  for (const std::string &each : here()) {
    const std::string prefix = each + "/";
    if (each == "/")
      continue;
    for (std::size_t at = shown.find(prefix); at != std::string::npos;
         at = shown.find(prefix, at))
      if (at == 0 || shown[at - 1] == ' ' || shown[at - 1] == '\'' ||
          shown[at - 1] == '(' || shown[at - 1] == '=')
        shown.erase(at, prefix.size());
      else
        at += prefix.size();
  }
  return shown;
}

namespace {
enum class FileKind : std::uint8_t { Other, C, Cxx, Header };
} // namespace

/// What a file is, by its extension.
static FileKind kindOf(llvm::StringRef file) {
  using namespace clang::driver;
  const llvm::StringRef extension = path::extension(file);
  if (extension.empty())
    return FileKind::Other;
  switch (types::lookupTypeForExtension(extension.drop_front())) {
  case types::TY_C:
    return FileKind::C;
  case types::TY_CXX:
  case types::TY_CXXModule:
    return FileKind::Cxx;
  case types::TY_CHeader:
  case types::TY_CXXHeader:
    return FileKind::Header;
  default:
    return FileKind::Other;
  }
}
bool isSource(llvm::StringRef file) {
  const FileKind kind = kindOf(file);
  return kind == FileKind::C || kind == FileKind::Cxx;
}

/// The sources in `directory`, and with `deep` below it, without hidden
/// directories and build trees.
static void sourcesIn(const std::string &directory, bool deep,
                      std::vector<std::string> &found) {
  std::error_code error;
  std::vector<std::string> entries;
  for (fs::directory_iterator at(directory, error), end; !error && at != end;
       at.increment(error))
    entries.push_back(at->path());
  std::ranges::sort(entries);
  for (const std::string &entry : entries) {
    if (path::filename(entry).starts_with("."))
      continue;
    if (fs::is_directory(entry)) {
      if (deep && !fs::exists(entry + "/CMakeCache.txt") &&
          !fs::exists(entry + "/compile_commands.json"))
        sourcesIn(entry, deep, found);
    } else if (isSource(entry)) {
      found.push_back(entry);
    }
  }
}

//===----------------------------------------------------------------------===//
// Flags
//===----------------------------------------------------------------------===//

std::vector<std::string> withoutOutputs(llvm::ArrayRef<std::string> flags) {
  static constexpr std::array<llvm::StringLiteral, 5> WithValue{
      "-o", "-MF", "-MT", "-MQ", "-MJ"};
  static constexpr std::array<llvm::StringLiteral, 13> Alone{
      "-c",
      "-S",
      "-E",
      "-M",
      "-MM",
      "-MD",
      "-MG",
      "-MMD",
      "-MP",
      "--serialize-diagnostics",
      "-fsyntax-only",
      "-fweavec-check",
      "-Wfatal-errors"};
  static constexpr std::array<llvm::StringLiteral, 9> Prefixes{
      "-MF",
      "-MT",
      "-MQ",
      "-MJ",
      "-fweavec-ledger=",
      "-fweavec-fix-wants=",
      "-save-temps",
      "-ferror-limit=",
      "-fmax-errors="};
  std::vector<std::string> kept;
  for (std::size_t i = 0; i < flags.size(); ++i) {
    const llvm::StringRef flag = flags[i];
    if (llvm::is_contained(WithValue, flag)) {
      ++i;
      continue;
    }
    // CMake's precompiled header is another compile's output, made with
    // other options; the header itself is included by the next flags.
    if (flag == "-Xclang" && i + 3 < flags.size() &&
        flags[i + 1] == "-include-pch") {
      i += 3;
      continue;
    }
    // (Every error is read, however many a build prints.)
    if (flag == "-Xclang" && i + 3 < flags.size() &&
        flags[i + 1] == "-ferror-limit") {
      i += 3;
      continue;
    }
    if (llvm::is_contained(Alone, flag) ||
        llvm::any_of(
            Prefixes,
            [&](llvm::StringRef each) { return flag.starts_with(each); }) ||
        (flag.starts_with("-o") && flag.size() > 2 && flag != "-object"))
      continue;
    kept.push_back(flag.str());
  }
  return kept;
}

/// Another compiler's flags as this one reads them: those Clang does not
/// know are taken out (GCC's `-fanalyzer`), and its warnings of the rest
/// that it does not use are not said.
static void translate(std::vector<std::string> &flags) {
  std::vector<const char *> arguments;
  arguments.reserve(flags.size());
  for (const std::string &flag : flags)
    arguments.push_back(flag.c_str());
  unsigned index = 0;
  unsigned count = 0;
  const llvm::opt::InputArgList parsed = clang::getDriverOptTable().ParseArgs(
      arguments, index, count,
      llvm::opt::Visibility(clang::options::ClangOption));
  std::set<unsigned> unknown;
  for (const llvm::opt::Arg *each : parsed)
    if (each->getOption().getKind() == llvm::opt::Option::UnknownClass)
      unknown.insert(each->getIndex());
  std::vector<std::string> kept;
  for (unsigned i = 0; i < flags.size(); ++i)
    if (!unknown.contains(i) ||
        llvm::StringRef(flags[i]).starts_with("-fweavec") ||
        llvm::StringRef(flags[i]).starts_with("-fno-weavec"))
      kept.push_back(std::move(flags[i]));
  kept.insert(kept.begin(),
              {"-Qunused-arguments", "-Wno-unknown-warning-option",
               "-Wno-ignored-optimization-argument", "-Wno-ignored-gch"});
  flags = std::move(kept);
}

/// The target a cross compiler's name says (`aarch64-linux-gnu-g++`).
static std::string targetOf(llvm::StringRef compiler) {
  const std::size_t dash = compiler.rfind('-');
  if (dash == llvm::StringRef::npos)
    return {};
  llvm::StringRef prefix = compiler.take_front(dash);
  // (`x86_64-linux-gnu-gcc-13`.)
  if (llvm::all_of(compiler.drop_front(dash + 1),
                   [](char c) { return llvm::isDigit(c) || c == '.'; })) {
    const std::size_t before = prefix.rfind('-');
    if (before == llvm::StringRef::npos)
      return {};
    prefix = prefix.take_front(before);
  }
  const llvm::Triple target(prefix);
  if (target.getArch() == llvm::Triple::UnknownArch || !prefix.contains('-') ||
      target.getArch() ==
          llvm::Triple(llvm::sys::getDefaultTargetTriple()).getArch())
    return {};
  return prefix.str();
}

/// A unit from a command: the words of a compile of `source`. Nothing for
/// one that compiles something else (a precompiled header, assembly).
static std::optional<ProjectUnit> unitOf(std::vector<std::string> words,
                                         const std::string &source,
                                         const std::string &directory) {
  // What runs the compiler is not the compiler.
  static constexpr std::array<llvm::StringLiteral, 6> Wrappers{
      "ccache", "sccache", "distcc", "icecc", "gomacc", "buildcache"};
  std::size_t first = 0;
  while (first < words.size() &&
         llvm::is_contained(Wrappers, path::stem(words[first])))
    ++first;
  if (first >= words.size())
    return std::nullopt;
  const llvm::StringRef compiler = path::filename(words[first]);
  ProjectUnit unit;
  unit.source = source;
  unit.directory = directory;
  unit.cxx = compiler.contains("++") || kindOf(source) == FileKind::Cxx;
  std::vector<std::string> flags;
  bool language = false;
  for (std::size_t i = first + 1; i < words.size(); ++i) {
    const llvm::StringRef word = words[i];
    if (word == "--" || absoluteFrom(word, directory) == source)
      continue;
    llvm::StringRef named = word;
    if (word == "-x" && i + 1 < words.size())
      named = words[i + 1];
    else if (!named.consume_front("-x"))
      named = "";
    if (!named.empty()) {
      if (named != "c" && named != "c++" && named != "none")
        return std::nullopt;
      language = named != "none";
      unit.cxx = language ? named == "c++" : unit.cxx;
    }
    if (word == "-fno-weavec")
      unit.foreign = true;
    else if (word == "-fweavec")
      unit.foreign = false;
    else if (word == "-fweavec-safe" || word == "-fno-weavec-safe")
      unit.safe = word == "-fweavec-safe";
    if (word.starts_with("--driver-mode="))
      unit.cxx = word.ends_with("g++");
    flags.push_back(word.str());
  }
  if (!language && !isSource(source))
    return std::nullopt;
  unit.flags = withoutOutputs(flags);
  if (!compiler.starts_with("weavec-")) {
    translate(unit.flags);
    if (const std::string target = targetOf(compiler); !target.empty())
      unit.flags.insert(unit.flags.begin(), "--target=" + target);
  }
  return unit;
}

//===----------------------------------------------------------------------===//
// The compile database
//===----------------------------------------------------------------------===//

/// How much of what the database `file` compiles the rules are asked for: 0 if
/// nothing (a build with -fno-weavec, to compare with), 2 if it says
/// -fweavec-safe.
static unsigned safetyOf(const std::string &file) {
  const auto buffer = llvm::MemoryBuffer::getFile(file);
  if (!buffer)
    return 0;
  const llvm::StringRef text = (*buffer)->getBuffer();
  if (text.contains("-fweavec-safe"))
    return 2;
  return text.contains("-fno-weavec") ? 0 : 1;
}

/// The database of the directory people are in: its own, a parent's, or one
/// in a build directory of either (`build`, `build/debug`, `out`); of
/// several, one of a safe build, and then the one written last. `others` are
/// those not taken.
static std::string discover(std::vector<std::string> &others) {
  std::string found;
  std::set<std::string> seen;
  fs::file_status best;
  unsigned safety = 0;
  const auto look = [&](const std::string &directory) {
    const std::string file = directory + "/compile_commands.json";
    fs::file_status status;
    if (fs::status(file, status) || !fs::is_regular_file(status))
      return;
    // (A link in the sources to the build's.)
    llvm::SmallString<256> real;
    if (!fs::real_path(file, real) && !seen.insert(real.str().str()).second)
      return;
    const unsigned own = safetyOf(file);
    others.push_back(file);
    if (found.empty() || own > safety ||
        (own == safety &&
         status.getLastModificationTime() > best.getLastModificationTime())) {
      found = file;
      best = status;
      safety = own;
    }
  };
  std::string here = currentDirectory();
  while (true) {
    look(here);
    std::error_code error;
    for (fs::directory_iterator at(here, error), end; !error && at != end;
         at.increment(error)) {
      const llvm::StringRef name = path::filename(at->path());
      if (!name.starts_with("build") && !name.starts_with("out") &&
          !name.starts_with("cmake-build") && name != "Build")
        continue;
      if (!fs::is_directory(at->path()))
        continue;
      look(at->path());
      std::error_code inner;
      for (fs::directory_iterator below(at->path(), inner);
           !inner && below != end; below.increment(inner))
        if (fs::is_directory(below->path()))
          look(below->path());
    }
    const llvm::StringRef parent = path::parent_path(here);
    if (!found.empty() || fs::exists(here + "/.git") || parent.empty() ||
        parent == here) {
      std::erase(others, found);
      return found;
    }
    here = parent.str();
  }
}

/// The `CMakeLists.txt` files of the units' directories that were changed after
/// the build of `project` was configured: what they add is not in its database.
static std::vector<std::string> newerLists(const Project &project) {
  const std::string build = path::parent_path(project.database).str();
  const auto cache = llvm::MemoryBuffer::getFile(build + "/CMakeCache.txt");
  if (!cache)
    return {};
  const llvm::StringRef key = "CMAKE_HOME_DIRECTORY:INTERNAL=";
  const std::size_t at = (*cache)->getBuffer().find(key);
  if (at == llvm::StringRef::npos)
    return {};
  const std::string home = (*cache)
                               ->getBuffer()
                               .substr(at + key.size())
                               .take_until([](char c) { return c == '\n'; })
                               .trim()
                               .str();
  llvm::sys::TimePoint<> configured;
  for (const char *written :
       {"/compile_commands.json", "/CMakeFiles/cmake.check_cache"})
    if (fs::file_status status; !fs::status(build + written, status))
      configured = std::max(configured, status.getLastModificationTime());
  std::set<std::string> directories = {home};
  for (const ProjectUnit &unit : project.units)
    for (llvm::StringRef directory = path::parent_path(unit.source);
         directory.starts_with(home + "/") &&
         directories.insert(directory.str()).second;
         directory = path::parent_path(directory)) {
    }
  std::vector<std::string> newer;
  for (const std::string &directory : directories) {
    const std::string file = directory + "/CMakeLists.txt";
    if (fs::file_status status; !fs::status(file, status) &&
                                status.getLastModificationTime() > configured)
      newer.push_back(file);
  }
  return newer;
}

/// The target of an object CMake names: `lib/CMakeFiles/core.dir/a.cpp.o` is
/// of `lib/core`.
static std::string targetOfObject(llvm::StringRef object) {
  const std::size_t end = object.find(".dir/");
  const std::size_t start = object.find("CMakeFiles/");
  if (end == llvm::StringRef::npos || start == llvm::StringRef::npos ||
      end < start)
    return {};
  return (object.take_front(start) +
          object.slice(start + llvm::StringRef("CMakeFiles/").size(), end))
      .str();
}

/// Reads the compile database: its units, each compile once.
static bool readDatabase(Project &project, std::string &error) {
  auto buffer = llvm::MemoryBuffer::getFile(project.database);
  if (!buffer) {
    error = "cannot read '" + project.database +
            "': " + buffer.getError().message();
    return false;
  }
  llvm::Expected<llvm::json::Value> parsed =
      llvm::json::parse((*buffer)->getBuffer());
  if (!parsed)
    llvm::consumeError(parsed.takeError());
  const llvm::json::Array *entries = parsed ? parsed->getAsArray() : nullptr;
  if (entries == nullptr) {
    error = "'" + project.database + "' is not a compile database";
    return false;
  }
  const std::string base = path::parent_path(project.database).str();
  std::set<std::tuple<std::string, std::string, std::vector<std::string>>> seen;
  std::set<std::string> missing;
  for (const llvm::json::Value &value : *entries) {
    const llvm::json::Object *entry = value.getAsObject();
    if (entry == nullptr)
      continue;
    const std::string directory =
        absoluteFrom(entry->getString("directory").value_or("."), base);
    const std::string source =
        absoluteFrom(entry->getString("file").value_or(""), directory);
    std::vector<std::string> words;
    if (const llvm::json::Array *arguments = entry->getArray("arguments")) {
      for (const llvm::json::Value &each : *arguments)
        words.push_back(each.getAsString().value_or("").str());
    } else {
      llvm::BumpPtrAllocator storage;
      llvm::StringSaver saver(storage);
      llvm::SmallVector<const char *, 64> split;
      llvm::cl::TokenizeGNUCommandLine(entry->getString("command").value_or(""),
                                       saver, split);
      words.assign(split.begin(), split.end());
    }
    std::string object = entry->getString("output").value_or("").str();
    if (const auto flag = llvm::find(words, "-o");
        object.empty() && flag != words.end() && flag + 1 != words.end())
      object = *(flag + 1);
    std::optional<ProjectUnit> unit =
        unitOf(std::move(words), source, directory);
    if (!unit)
      continue;
    unit->target = targetOfObject(object);
    if (!fs::exists(source)) {
      missing.insert(source);
      continue;
    }
    if (seen.emplace(source, directory, unit->flags).second)
      project.units.push_back(std::move(*unit));
  }
  project.missing.assign(missing.begin(), missing.end());
  return true;
}

/// The sources beside the database's that it does not have: a file added
/// since the build was configured.
static std::vector<std::string>
unlistedSources(const std::vector<ProjectUnit> &units,
                llvm::StringRef database) {
  const llvm::StringRef built = path::parent_path(database);
  std::set<std::string> directories;
  std::set<std::string> listed;
  for (const ProjectUnit &unit : units) {
    listed.insert(unit.source);
    const llvm::StringRef directory = path::parent_path(unit.source);
    // (A build tree's sources are generated, unless the database is beside
    // the sources.)
    if (directory == built || !isBelow(directory, built) ||
        !fs::exists(built + "/CMakeCache.txt"))
      directories.insert(directory.str());
  }
  std::vector<std::string> found;
  for (const std::string &directory : directories) {
    std::vector<std::string> sources;
    sourcesIn(directory, /*deep=*/false, sources);
    for (std::string &source : sources)
      if (!listed.contains(source))
        found.push_back(std::move(source));
  }
  return found;
}

/// The unit of the database whose flags a source it does not have most
/// likely needs: of the same language, in the nearest directory.
static const ProjectUnit *nearest(const std::vector<ProjectUnit> &units,
                                  llvm::StringRef source) {
  const bool cxx = kindOf(source) == FileKind::Cxx;
  const ProjectUnit *best = nullptr;
  std::size_t common = 0;
  for (const ProjectUnit &unit : units) {
    if ((kindOf(unit.source) == FileKind::Cxx) != cxx || unit.foreign)
      continue;
    std::size_t shared = 0;
    auto left = path::begin(unit.source);
    auto right = path::begin(source);
    for (; left != path::end(unit.source) && right != path::end(source) &&
           *left == *right;
         ++left, ++right)
      ++shared;
    if (best == nullptr || shared > common) {
      best = &unit;
      common = shared;
    }
  }
  return best;
}

bool findProject(const ProjectQuery &query, Project &project,
                 std::string &error) {
  if (!query.flagsGiven) {
    if (query.database.empty())
      project.database = discover(project.others);
    else
      project.database =
          absoluteFrom(fs::is_directory(query.database)
                           ? query.database + "/compile_commands.json"
                           : query.database);
  }
  if (project.database.empty() && query.paths.empty()) {
    error = query.flagsGiven
                ? "no source is named"
                : "no compile_commands.json here, in a parent or in a build "
                  "directory: configure the build to write one "
                  "(cmake -DCMAKE_EXPORT_COMPILE_COMMANDS=ON), or name the "
                  "sources and their flags (weavec check src -- -std=c++20 "
                  "-Iinclude)";
    return false;
  }
  if (!project.database.empty()) {
    if (!readDatabase(project, error))
      return false;
    project.newer = newerLists(project);
  }
  for (const std::string &each : query.paths)
    if (!fs::exists(each)) {
      error = "'" + each + "' does not exist";
      return false;
    }
  if (query.paths.empty()) {
    project.whole = true;
    project.unlisted = unlistedSources(project.units, project.database);
    return true;
  }

  // The units the paths select; a source the database does not have gets
  // the nearest one's flags, or those given.
  std::vector<ProjectUnit> all = std::move(project.units);
  project.units.clear();
  std::set<std::size_t> selected;
  std::vector<std::string> alone;
  for (const std::string &each : query.paths) {
    const std::string name = absoluteFrom(each);
    const bool directory = fs::is_directory(name);
    if (!directory && kindOf(name) == FileKind::Header) {
      if (project.database.empty()) {
        error = "'" + each + "' is a header: name a source that includes it";
        return false;
      }
      project.headers.push_back(name);
      continue;
    }
    if (!directory && !isSource(name)) {
      error = "'" + each + "' is not a C or C++ source";
      return false;
    }
    const std::size_t before = selected.size();
    for (std::size_t i = 0; i < all.size(); ++i)
      if (directory ? isBelow(all[i].source, name) : all[i].source == name)
        selected.insert(i);
    if (selected.size() != before)
      continue;
    std::vector<std::string> sources;
    if (directory)
      sourcesIn(name, /*deep=*/true, sources);
    else
      sources.push_back(name);
    if (sources.empty()) {
      error = "'" + each + "' has no C or C++ source";
      return false;
    }
    alone.insert(alone.end(), sources.begin(), sources.end());
  }
  if (!project.headers.empty()) {
    for (std::size_t i = 0; i < all.size(); ++i)
      selected.insert(i);
  }
  for (const std::string &source : alone) {
    ProjectUnit unit;
    unit.directory = currentDirectory();
    unit.flags = withoutOutputs(query.flags);
    if (const ProjectUnit *near = nearest(all, source); near != nullptr) {
      unit = *near;
      project.guessed.push_back(source);
    }
    unit.source = source;
    unit.cxx = kindOf(source) == FileKind::Cxx;
    project.units.push_back(std::move(unit));
  }
  for (const std::size_t i : selected)
    project.units.push_back(std::move(all[i]));
  return true;
}

//===----------------------------------------------------------------------===//
// Running the compiler
//===----------------------------------------------------------------------===//

unsigned defaultJobs() {
  return std::max(1U, std::thread::hardware_concurrency());
}

std::string cacheDirectory(llvm::StringRef name) {
  llvm::SmallString<256> directory;
  if (const char *given = std::getenv("WEAVEC_CACHE_DIR"))
    directory = given;
  else if (llvm::sys::path::cache_directory(directory))
    llvm::sys::path::append(directory, "weavec");
  if (directory.empty())
    return "";
  llvm::sys::path::append(directory, name);
  std::ignore = llvm::sys::fs::make_absolute(directory);
  if (llvm::sys::fs::create_directories(directory) ||
      llvm::sys::fs::access(directory, llvm::sys::fs::AccessMode::Write))
    return "";
  return directory.str().str();
}

/// Says in the log of `run`, whose compile a signal ended, that it did: what a
/// crash prints is no error of the program's.
static void noteCrash(const CompilerRun &run) {
  const auto source =
      llvm::find_if(llvm::reverse(run.arguments), [](llvm::StringRef each) {
        return !each.starts_with("-");
      });
  std::error_code failed;
  llvm::raw_fd_ostream log(run.log, failed, fs::CD_OpenAlways, fs::FA_Write,
                           fs::OF_Append);
  if (!failed)
    log << '\n'
        << (source == run.arguments.rend() ? "weavec" : *source)
        << ": error: the compiler crashed on this file, which is a bug in "
           "WeaveC: please report it at "
           "https://github.com/weavefoundry/weavec/issues\n";
}

bool runCompilers(const std::string &executable,
                  llvm::ArrayRef<CompilerRun> runs, unsigned parallel,
                  std::string &error) {
  const std::string start = currentDirectory();
  std::mutex starting;
  std::atomic<std::size_t> next{0};
  // A child is given its directory by this process being in it when the
  // child starts, so one starts at a time.
  const auto work = [&] {
    while (true) {
      const std::size_t i = next++;
      if (i >= runs.size())
        return;
      const CompilerRun &run = runs[i];
      std::vector<llvm::StringRef> arguments{executable};
      arguments.insert(arguments.end(), run.arguments.begin(),
                       run.arguments.end());
      const std::array<std::optional<llvm::StringRef>, 3> redirects{
          llvm::StringRef(""), llvm::StringRef(run.log),
          llvm::StringRef(run.log)};
      llvm::sys::ProcessInfo child;
      {
        const std::scoped_lock lock(starting);
        std::string message;
        bool failed = false;
        if (const std::error_code code = fs::set_current_path(run.directory)) {
          failed = true;
          message = "'" + run.directory + "': " + code.message();
        } else {
          child = llvm::sys::ExecuteNoWait(executable, arguments, std::nullopt,
                                           redirects, 0, &message, &failed);
          std::ignore = fs::set_current_path(start);
        }
        if (failed) {
          if (error.empty())
            error = message;
          continue;
        }
      }
      // (Negative: a signal ended it.)
      if (llvm::sys::Wait(child, /*SecondsToWait=*/std::nullopt).ReturnCode < 0)
        noteCrash(run);
    }
  };
  std::vector<std::thread> workers;
  const std::size_t count =
      std::min<std::size_t>(std::max(parallel, 1U), runs.size());
  workers.reserve(count);
  for (std::size_t i = 1; i < count; ++i)
    workers.emplace_back(work);
  work();
  for (std::thread &worker : workers)
    worker.join();
  return error.empty();
}

} // namespace weavec::frontend

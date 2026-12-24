//===- New.cpp - weavec new, weavec agents --------------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0059 §9. A project that builds, tests and passes the rules from the
// start, and the instructions of the agent that goes on with it. The files
// are those of resources/new; `@NAME@` and the like are filled in.
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Command.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <array>
#include <cstddef>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace weavec::frontend {

static constexpr llvm::StringLiteral NewHelp =
    R"(usage: weavec new [--lang=c|c++] [--name=<name>] <directory>

Starts a project: a program in safe C++ (the default) or safe C, a test,
CMakeLists.txt with presets for a checked and a fast build, .gitignore, and
AGENTS.md, the instructions for a coding agent. What it writes builds, passes
its test and 'weavec check --deny-exempt'. Files that are there already are
never changed: if the directory has one of the same name, nothing is written.

  --lang=c, --lang=c++    the language
  --name=<name>           the project's name (default: the directory's)
)";

static constexpr llvm::StringLiteral AgentsHelp =
    R"(usage: weavec agents [--lang=c|c++]

Prints instructions about memory safety for a coding agent, to add to the
AGENTS.md (or CLAUDE.md, or the like) of a project:

  weavec agents >> AGENTS.md

  --lang=c, --lang=c++    only what one language needs (default: both)
)";

/// The language of `--lang=`: "c", "c++", or empty.
static bool languageOption(llvm::StringRef arg, std::string &language) {
  if (!arg.consume_front("--lang="))
    return false;
  const std::string name = arg.lower();
  if (name == "c")
    language = "c";
  else if (name == "c++" || name == "cxx" || name == "cpp")
    language = "c++";
  else
    return false;
  return true;
}

/// The instructions, without the section of a language not asked for.
static std::string agentsText(llvm::StringRef language) {
#include "AgentsText.inc"
  llvm::StringRef rest(AgentsTextData, AgentsTextSize);
  if (language.empty())
    return rest.str();
  const llvm::StringRef other =
      language == "c" ? "\n### Safe C++\n" : "\n### Safe C\n";
  const std::size_t start = rest.find(other);
  if (start == llvm::StringRef::npos)
    return rest.str();
  const std::size_t end = rest.find("\n### ", start + other.size());
  return (rest.take_front(start) + rest.substr(end)).str();
}

/// A name CMake accepts for a target: letters, digits, '_' and '-'.
static std::string targetName(llvm::StringRef name) {
  std::string out;
  for (const char c : name)
    out += llvm::isAlnum(c) || c == '_' || c == '-' ? c : '_';
  if (out.empty() || !llvm::isAlpha(out.front()))
    out.insert(0, "app_");
  return out;
}

static std::string filledIn(llvm::StringRef text, llvm::StringRef name,
                            bool cxx) {
  const std::array<std::pair<llvm::StringRef, llvm::StringRef>, 3> values = {
      {{"@NAME@", name},
       {"@LANG@", cxx ? "CXX" : "C"},
       {"@COMPILER@", cxx ? "weavec-c++" : "weavec-cc"}}};
  std::string out;
  while (!text.empty()) {
    const std::size_t at = text.find('@');
    out += text.take_front(at);
    if (at == llvm::StringRef::npos)
      break;
    text = text.substr(at);
    const auto *found = llvm::find_if(
        values, [&](const auto &each) { return text.starts_with(each.first); });
    const std::size_t length =
        found == std::end(values) ? 1 : found->first.size();
    out += found == std::end(values) ? text.take_front(1) : found->second;
    text = text.drop_front(length);
  }
  return out;
}

int runAgents(llvm::ArrayRef<const char *> operands) {
  std::string language;
  for (const llvm::StringRef arg : operands) {
    if (arg == "--help" || arg == "-h") {
      llvm::outs() << AgentsHelp;
      return 0;
    }
    if (!languageOption(arg, language)) {
      llvm::errs() << "weavec: agents: unexpected '" << arg
                   << "' ('weavec agents --help' lists the options)\n";
      return 2;
    }
  }
  llvm::outs() << agentsText(language);
  return 0;
}

int runNew(llvm::ArrayRef<const char *> operands) {
  std::string language = "c++";
  std::string name;
  std::string directory;
  for (const llvm::StringRef arg : operands) {
    if (arg == "--help" || arg == "-h") {
      llvm::outs() << NewHelp;
      return 0;
    }
    if (languageOption(arg, language))
      continue;
    if (arg.starts_with("--name=")) {
      name = arg.split('=').second.str();
      continue;
    }
    if (arg.starts_with("-") || !directory.empty()) {
      llvm::errs() << "weavec: new: unexpected '" << arg
                   << "' ('weavec new --help' lists the options)\n";
      return 2;
    }
    directory = arg.str();
  }
  if (directory.empty()) {
    llvm::errs() << "weavec: new: name a directory ('weavec new --help')\n";
    return 2;
  }
  llvm::SmallString<256> root(directory);
  std::ignore = llvm::sys::fs::make_absolute(root);
  llvm::sys::path::remove_dots(root, /*remove_dot_dot=*/true);
  name = targetName(name.empty() ? llvm::sys::path::filename(root)
                                 : llvm::StringRef(name));
  const bool cxx = language == "c++";

#include "NewProjectText.inc"
  std::vector<std::pair<std::string, std::string>> files;
  llvm::SmallVector<llvm::StringRef, 16> parts;
  llvm::StringRef(NewProjectTextData, NewProjectTextSize)
      .split(parts, '\0', -1, /*KeepEmpty=*/false);
  for (const llvm::StringRef part : parts) {
    auto [path, text] = part.split('\n');
    path.consume_front("new/");
    std::string contents = filledIn(text, name, cxx);
    if (path == "ignore") {
      path = ".gitignore";
    } else if (path == "presets.json") {
      path = "CMakePresets.json";
    } else if (path == "instructions.md") {
      path = "AGENTS.md";
      contents += agentsText(language);
    } else if (!path.consume_front(language + "/")) {
      continue;
    }
    files.emplace_back(path.str(), std::move(contents));
  }

  const auto placeOf = [&](llvm::StringRef path) {
    llvm::SmallString<256> place(root);
    llvm::sys::path::append(place, path);
    return place;
  };
  for (const auto &[path, contents] : files) {
    if (llvm::sys::fs::exists(placeOf(path))) {
      llvm::errs() << "weavec: new: '" << placeOf(path)
                   << "' is there already; nothing is written\n";
      return 1;
    }
  }
  for (const auto &[path, contents] : files) {
    const llvm::SmallString<256> place = placeOf(path);
    std::error_code failed =
        llvm::sys::fs::create_directories(llvm::sys::path::parent_path(place));
    if (!failed) {
      llvm::raw_fd_ostream out(place, failed);
      if (!failed) {
        out << contents;
        out.close();
        failed = out.error();
        out.clear_error();
      }
    }
    if (failed) {
      llvm::errs() << "weavec: new: cannot write '" << place
                   << "': " << failed.message() << '\n';
      return 2;
    }
  }
  llvm::outs() << "weavec: '" << name << "', a project in safe "
               << (cxx ? "C++" : "C") << ", is in " << directory << ":\n";
  for (const auto &[path, contents] : files)
    llvm::outs() << "  " << path << '\n';
  llvm::outs() << "next: cd " << directory
               << " && cmake --preset checked && weavec check\n";
  return 0;
}

} // namespace weavec::frontend

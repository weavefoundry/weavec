//===- Project.h - The compiles of a project --------------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0059 §2. `weavec check`, `weavec fix` and `weavec audit` work on a
// project: the units its compile database names, or the sources a person
// does, each with the flags it is built with, compiled by this compiler for
// what its rules say and for nothing else.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_FRONTEND_PROJECT_H
#define WEAVEC_FRONTEND_PROJECT_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <string>
#include <vector>

namespace weavec::frontend {

/// One compile of a project.
struct ProjectUnit {
  /// The source, absolute, and the directory it is compiled in.
  std::string source;
  std::string directory;
  /// Its flags: without the compiler, the source and what it writes.
  std::vector<std::string> flags;
  bool cxx = false;
  /// Its command says `-fweavec-safe`, or `-fno-weavec`.
  bool safe = false;
  bool foreign = false;
  /// What it is linked into, as far as its object's path says (CMake's
  /// `<target>.dir`); empty when it does not.
  std::string target;
};

/// What a command line says of the project.
struct ProjectQuery {
  /// `-p`: a compile database, or its directory.
  std::string database;
  /// The sources, headers and directories named, as they are written.
  std::vector<std::string> paths;
  /// What follows `--`.
  bool flagsGiven = false;
  std::vector<std::string> flags;
};

/// The units a query names.
struct Project {
  /// The compile database; empty for none.
  std::string database;
  std::vector<ProjectUnit> units;
  /// Headers named, absolute: `units` is then every unit, for the caller to
  /// keep those that read one.
  std::vector<std::string> headers;
  /// The units are all of the database's.
  bool whole = false;
  /// Sources of the database that are not there; sources beside its
  /// sources that it does not have; and sources named that it does not
  /// have, given the flags of the nearest one it has.
  std::vector<std::string> missing;
  std::vector<std::string> unlisted;
  std::vector<std::string> guessed;
  /// Other databases that were found beside the one taken.
  std::vector<std::string> others;
  /// CMake's files for the units that changed after the build was configured.
  std::vector<std::string> newer;
};

/// Finds the units `query` names. False, with `error`, when it cannot.
bool findProject(const ProjectQuery &query, Project &project,
                 std::string &error);

/// Whether a file is a C or C++ source, by its name.
[[nodiscard]] bool isSource(llvm::StringRef file);

/// `name` made absolute against `base` (the current directory, if empty),
/// without `.` and `..`.
[[nodiscard]] std::string absoluteFrom(llvm::StringRef name,
                                       llvm::StringRef base = "");
/// `path` as a person in the current directory writes it: relative when it
/// is below it.
[[nodiscard]] std::string shownPath(llvm::StringRef path);
/// `count` of `what`, a noun: `no errors`, `1 error`, `2 errors`.
[[nodiscard]] std::string counted(std::size_t count, llvm::StringRef what);
/// A message with each path in it as `shownPath` writes it.
[[nodiscard]] std::string shownText(llvm::StringRef text);

/// A compile command's flags without what it writes (`-o`, `-MF`, `-c`) and
/// what limits the errors it prints, and without WeaveC's flags for a ledger.
[[nodiscard]] std::vector<std::string>
withoutOutputs(llvm::ArrayRef<std::string> flags);

/// A run of this compiler: in a directory, with arguments (after the
/// program's name), its output in a file.
struct CompilerRun {
  std::string directory;
  std::vector<std::string> arguments;
  std::string log;
};

/// Runs each of `runs`, `parallel` at a time. False, with `error`, when one
/// could not be started.
bool runCompilers(const std::string &executable,
                  llvm::ArrayRef<CompilerRun> runs, unsigned parallel,
                  std::string &error);

/// As many jobs as the machine runs at once.
[[nodiscard]] unsigned defaultJobs();

/// The directory `name` of WeaveC's cache ($WEAVEC_CACHE_DIR, or `weavec` in
/// the user's cache directory), made if it is not there; empty if nothing can
/// be written there.
[[nodiscard]] std::string cacheDirectory(llvm::StringRef name);

} // namespace weavec::frontend

#endif // WEAVEC_FRONTEND_PROJECT_H

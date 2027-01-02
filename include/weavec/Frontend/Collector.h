//===- Collector.h - A compile's diagnostics as data ------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0059 §4. Under `weavec check` a compile prints nothing: its errors,
// its warnings and their notes are collected, and the ledger carries them to
// the command that merges and prints them.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_FRONTEND_COLLECTOR_H
#define WEAVEC_FRONTEND_COLLECTOR_H

#include "weavec/Frontend/RuleFix.h"

#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/SourceLocation.h"

#include <string>
#include <vector>

namespace clang {
class SourceManager;
} // namespace clang

namespace weavec::frontend {

/// The absolute path, with symbolic links resolved, of the file `at` is in;
/// empty for none.
[[nodiscard]] std::string absolutePath(const clang::SourceManager &sources,
                                       clang::SourceLocation at);

/// The files a unit read: the project's, by their contents, and, if
/// `system` is given, the system's, by their size and time of change.
void listFiles(const clang::SourceManager &sources,
               std::vector<ReadFile> &project,
               std::vector<SystemFile> *system = nullptr);

/// Keeps what a compile would print.
class DiagnosticCollector final : public clang::DiagnosticConsumer {
public:
  void HandleDiagnostic(clang::DiagnosticsEngine::Level level,
                        const clang::Diagnostic &info) override;

  /// Gives the notes of each rule error to the error of `errors` it is, and
  /// returns the rest: the errors and warnings that are not a rule's.
  [[nodiscard]] std::vector<CompileDiagnostic>
  settle(std::vector<RuleError> &errors);

private:
  std::vector<CompileDiagnostic> collected;
};

} // namespace weavec::frontend

#endif // WEAVEC_FRONTEND_COLLECTOR_H

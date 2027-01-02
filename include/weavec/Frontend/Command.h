//===- Command.h - weavec, the command --------------------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0059 §1. `weavec` is the compiler's program under a third name: its
// first argument is a command, for a project and not for one compile.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_FRONTEND_COMMAND_H
#define WEAVEC_FRONTEND_COMMAND_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <string>

namespace weavec::frontend {

/// Whether the program was started as `weavec`.
[[nodiscard]] bool isCommandName(llvm::StringRef argv0);

/// `weavec <command> ...`; `argv` starts with the program's name.
int runCommand(llvm::ArrayRef<const char *> argv, void *mainAddress);

/// `weavec check` (§2 to §7): 0 when there is no error, 1 when there is one,
/// 2 when the check could not be made.
int runCheck(llvm::ArrayRef<const char *> operands,
             const std::string &executable);

/// `weavec fix` (RFC 0049 §6, RFC 0056 §8) and `weavec audit` (RFC 0042
/// §10): of the ledgers named, or of the project's units, surveyed first.
int runFix(llvm::ArrayRef<const char *> operands,
           const std::string &executable);
int runAudit(llvm::ArrayRef<const char *> operands,
             const std::string &executable);

/// `weavec new` and `weavec agents` (§9).
int runNew(llvm::ArrayRef<const char *> operands);
int runAgents(llvm::ArrayRef<const char *> operands);

/// `weavec explain [<rule>... | all]` (RFC 0043 §12): the rules'
/// explanations (resources/safe/rules.md); alone, their list.
int runExplain(llvm::ArrayRef<const char *> operands);

} // namespace weavec::frontend

#endif // WEAVEC_FRONTEND_COMMAND_H

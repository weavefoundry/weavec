//===- Command.cpp - weavec, the command ----------------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Command.h"

#include "weavec/Config/Version.h"
#include "weavec/Frontend/Driver.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <string>

namespace weavec::frontend {

static constexpr llvm::StringLiteral CommandHelp =
    R"(weavec, the command of WeaveC, a compiler for memory-safe C and C++

  weavec check     check a project, or some of its files, against the rules
  weavec fix       write the fixes that errors carry
  weavec explain   print a rule's page: what it rejects, why, what to write
  weavec audit     list what safe code trusts
  weavec new       start a project
  weavec agents    print instructions for a coding agent
  weavec symbolize name the frames of a saved report

'weavec <command> --help' describes a command. The compilers are weavec-cc and
weavec-c++, which take Clang's options ('weavec-cc --help-weavec' lists
WeaveC's).
)";

bool isCommandName(llvm::StringRef argv0) {
  return llvm::sys::path::stem(argv0) == "weavec";
}

int runCommand(llvm::ArrayRef<const char *> argv, void *mainAddress) {
  const llvm::StringRef command = argv.size() < 2 ? "--help" : argv[1];
  const llvm::ArrayRef<const char *> operands =
      argv.size() < 2 ? argv.drop_front() : argv.drop_front(2);
  const std::string executable =
      llvm::sys::fs::getMainExecutable(argv[0], mainAddress);
  if (command == "check")
    return runCheck(operands, executable);
  if (command == "fix")
    return runFix(operands, executable);
  if (command == "audit")
    return runAudit(operands, executable);
  if (command == "explain")
    return runExplain(operands);
  if (command == "new")
    return runNew(operands);
  if (command == "agents")
    return runAgents(operands);
  if (command == "symbolize")
    return runSymbolizer(operands);
  if (command == "--version" || command == "-V" || command == "version") {
    llvm::outs() << "weavec " WEAVEC_VERSION_STRING "\n";
    return 0;
  }
  if (command == "--help" || command == "-h" || command == "help") {
    llvm::outs() << CommandHelp;
    return argv.size() < 2 ? 2 : 0;
  }
  llvm::errs() << "weavec: error: no command '" << command
               << "' ('weavec --help' lists them";
  if (command.starts_with("-") || command.contains('.'))
    llvm::errs() << "; the compilers are weavec-cc and weavec-c++";
  llvm::errs() << ")\n";
  return 2;
}

} // namespace weavec::frontend

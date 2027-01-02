//===- main.cpp - weavec-cc, weavec-c++ and weavec
//-------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// One program under three names. `weavec-cc` and `weavec-c++` are drop-in C and
// C++ compilers: Clang's driver with WeaveC's passes and rules in every
// compile (RFC 0035, RFC 0039, RFC 0041), and its runtime in every link.
// `weavec` is the command that works on a project (RFC 0059).
//
//   weavec-cc -c foo.c -o foo.o
//   CC=weavec-cc make
//   weavec check
//
// `weavec-cc --help-weavec` lists WeaveC's flags; every other is Clang's.
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Driver.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/Support/InitLLVM.h"

#include <cstddef>

namespace {
// Any symbol inside this executable works for locating it on disk.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
int mainExecutableAnchor = 0;
} // namespace

int main(int argc, const char **argv) {
  llvm::InitLLVM init(argc, argv);
  return weavec::frontend::runDriver(
      llvm::ArrayRef(argv, static_cast<std::size_t>(argc)),
      &mainExecutableAnchor);
}

//===- Driver.cpp - weavec-cc, the compiler driver ------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Driver.h"

#include "weavec/Config/Version.h"
#include "weavec/Frontend/Collector.h"
#include "weavec/Frontend/Command.h"
#include "weavec/Frontend/Definitions.h"
#include "weavec/Frontend/EnforcementLedger.h"
#include "weavec/Frontend/GuardPass.h"
#include "weavec/Frontend/ResourceDir.h"
#include "weavec/Frontend/SafeCheck.h"
#include "weavec/Frontend/UnsafeRegions.h"

#include "clang/AST/ASTConsumer.h"
#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/DiagnosticIDs.h"
#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Basic/DiagnosticSema.h"
#include "clang/Basic/Sanitizers.h"
#include "clang/CodeGen/CodeGenAction.h"
#include "clang/Driver/Action.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Driver.h"
#include "clang/Driver/InputInfo.h"
#include "clang/Driver/Job.h"
#include "clang/Driver/ToolChain.h"
#include "clang/Driver/Types.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/CompilerInvocation.h"
#include "clang/Frontend/FrontendAction.h"
#include "clang/Frontend/FrontendActions.h"
#include "clang/Frontend/MultiplexConsumer.h"
#include "clang/Frontend/TextDiagnosticBuffer.h"
#include "clang/Frontend/TextDiagnosticPrinter.h"
#include "clang/Lex/PreprocessorOptions.h"

#include "llvm/ADT/IntrusiveRefCntPtr.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Object/Archive.h"
#include "llvm/Object/Binary.h"
#include "llvm/Object/ObjectFile.h"
#include "llvm/Object/SymbolicFile.h"
#include "llvm/Option/ArgList.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifndef WEAVEC_RUNTIME_ABI
#define WEAVEC_RUNTIME_ABI 0
#endif

namespace weavec::frontend {

//===----------------------------------------------------------------------===//
// Flags
//===----------------------------------------------------------------------===//

/// `invalid value 'x' in '-fweavec-checks=x'; expected trap, ...`.
static std::string invalidValue(llvm::StringRef arg, llvm::StringRef value,
                                llvm::StringRef expected) {
  return "invalid value '" + value.str() + "' in '" + arg.str() +
         "'; expected " + expected.str();
}

/// The WeaveC flags spelled `<flag>=<value>`. True if `arg` is one; `error`
/// then says what is wrong with it, if anything.
static bool consumeValueFlag(DriverOptions &options, llvm::StringRef arg,
                             std::string &error) {
  static constexpr std::array<llvm::StringLiteral, 6> Names{
      "-fweavec-checks",    "-fweavec-ledger",      "-fweavec-safe-checks",
      "-fweavec-fix-wants", "-fweavec-safe-bounds", "-fweavec-contracts"};
  const auto [flag, value] = arg.split('=');
  if (!llvm::is_contained(Names, flag))
    return false;
  if (flag == arg || value.empty()) {
    error = "missing value for '" + flag.str() + "'";
    return true;
  }
  if (flag == "-fweavec-checks") {
    if (value == "trap")
      options.checks = DriverOptions::Checks::Trap;
    else if (value == "report")
      options.checks = DriverOptions::Checks::Report;
    else if (value == "verify")
      options.checks = DriverOptions::Checks::Verify;
    else if (value == "none")
      options.checks = DriverOptions::Checks::None;
    else
      error = invalidValue(arg, value, "trap, report, verify or none");
  } else if (flag == "-fweavec-safe-checks") {
    if (value == "bounds" || value == "full") {
      options.safeFull = value == "full";
      options.safeChecksGiven = true;
    } else {
      error = invalidValue(arg, value, "bounds or full");
    }
  } else if (flag == "-fweavec-safe-bounds") {
    if (value == "found" || value == "declared")
      options.foundBounds = value == "found";
    else
      error = invalidValue(arg, value, "found or declared");
  } else if (flag == "-fweavec-fix-wants") {
    options.fixWants = value.str();
  } else if (flag == "-fweavec-contracts") {
    options.contracts.push_back(value.str());
  } else {
    options.ledger = value.str();
  }
  options.spellings.push_back(arg.str());
  return true;
}

bool DriverOptions::consume(llvm::StringRef arg, std::string &error) {
  if (consumeValueFlag(*this, arg, error))
    return true;
  if (arg == "-fno-weavec-rpath") {
    rpath = std::string();
    return true;
  }
  if (llvm::StringRef dir = arg; dir.consume_front("-fweavec-rpath")) {
    if (!dir.consume_front("=") || dir.empty())
      error = "missing value for '-fweavec-rpath'";
    else
      rpath = dir.str();
    return true;
  }
  bool value = true;
  llvm::StringRef name = arg;
  if (name.consume_front("-fno-")) {
    value = false;
  } else if (!name.consume_front("-f")) {
    return false;
  }
  if (name == "weavec") {
    enabled = value;
  } else if (name == "weavec-asan-compat") {
    asanCompat = value;
  } else if (name == "weavec-colors") {
    colors = value;
  } else if (name == "weavec-zero-init") {
    zeroInit = value;
  } else if (name == "weavec-safe") {
    safe = value;
  } else if (name == "weavec-safe-survey") {
    survey = value;
  } else if (name == "weavec-check") {
    check = value;
  } else if (name == "weavec-typed") {
    // RFC 0043 §1: one safe tier.
    error = "'" + arg.str() +
            "' was removed: -fweavec-safe makes a unit safe, with typed "
            "memory and ownership (RFC 0043)";
    return true;
  } else if (name == "weavec-summary") {
    summary = value;
  } else if (name == "weavec-definitions") {
    // RFC 0051 §5.2: the link's own; not forwarded to -cc1 jobs.
    definitions = value;
    return true;
  } else {
    if (!name.starts_with("weavec"))
      return false;
    error = "unknown WeaveC flag '" + arg.str() + "'";
    return true;
  }
  spellings.push_back(arg.str());
  return true;
}

llvm::StringRef driverFlagsHelp() {
  return R"(WeaveC's flags of weavec-cc and weavec-c++; every other flag is Clang's.

  -fweavec, -fno-weavec
      Guard memory accesses (the default), or compile as plain Clang.
  -fweavec-checks=trap|report|verify|none
      What a failed guard does: trap (the default); report it once per site
      and continue; trap, with every guard a local proof removed kept as a
      monitor (verify); or nothing is guarded (none).
  -fweavec-zero-init, -fno-weavec-zero-init
      Zero-initialize locals (default: on unless -fweavec-checks=none).
  -fweavec-ledger=<path>
      Write the unit's enforcement ledger: what was guarded, proven or left
      unguarded, access by access. A directory (a value ending in '/')
      receives <object>.ledger.json per unit; a file receives one ledger.
  -fweavec-summary, -fno-weavec-summary
      Print the summary line on stderr (default: when a ledger is written).
  -fweavec-asan-compat, -fno-weavec-asan-compat
      Compile as AddressSanitizer would for the source: __SANITIZE_ADDRESS__
      and __has_feature(address_sanitizer) (default: on).
  -fweavec-colors, -fno-weavec-colors
      Check an access computed from a pointer against the color of the
      pointer's object, so that a jump into a neighbor traps (default: on).
  -fweavec-safe, -fno-weavec-safe
      Make every function the unit defines outside system headers safe
      (RFC 0041, RFC 0042, RFC 0043): checked when compiled against Safe C's
      rules, typed memory's and ownership's; its accesses checked against
      the bounds its pointers declare, which it believes of pointers loaded
      from memory. Code that is not safe is trusted to keep those bounds and
      owners; the audit lists it. WEAVEC_GUARDED keeps a function guarded.
      Without the flag, WEAVEC_SAFE marks one function.
  -fweavec-safe-checks=bounds|full
      Safe functions' accesses are checked against what they hold (bounds,
      the default with -O1 and above), or keep their guards as well, so
      that a use after free in safe code is reported as in guarded code
      (full, the default without optimization; RFC 0048).
  -fweavec-safe-bounds=found|declared
      A pointer with no declared bound that a safe function indexes, steps
      or gives to a call that reads past its first object is bounded when
      the function runs, by the objects the runtime's records show around
      it (found, the default; RFC 0056): the ledger and 'weavec audit' list
      these bounds. With declared such a use is an error ('index-single',
      'call-args') and every bound is written.
  -fweavec-contracts=<header>
      Include <header> in every C and C++ unit, after the command line's
      own -include files: the contracts (WEAVEC_FOREIGN declarations) of a
      library WeaveC did not compile, for a build whose sources are not
      edited (RFC 0057). May be given more than once.
  -fweavec-safe-survey, -fno-weavec-safe-survey
      Also run the rules over the functions that are not safe, without
      printing or failing on their errors: the ledger counts them by rule,
      and 'weavec audit' prints the files ready to mark WEAVEC_SAFE_FILE
      and what blocks the rest (RFC 0047).
  -fweavec-definitions, -fno-weavec-definitions
      Before a link, compare what its safe units believe of the types,
      functions and globals they share, and refuse to link units that
      disagree (default: on; RFC 0051). Off, the link says so.
  -fweavec-rpath=<dir>, -fno-weavec-rpath
      Where a linked image finds the runtime's library (libweavec_rt):
      <dir> ($ORIGIN, @loader_path or an installation path) instead of the
      toolchain's runtime directory, or no rpath at all.

The project's commands (checking, fixing, explaining, auditing) are weavec's:
'weavec --help'.
)";
}

//===----------------------------------------------------------------------===//
// The -cc1 step
//===----------------------------------------------------------------------===//

/// RFC 0038 §6: Clang's action for a `-cc1` job: code generation,
/// preprocessing, syntax checks, precompiled headers and modules, and the
/// dumps. (Clang's own selection, in clangFrontendTool, links the static
/// analyzer and its solver into the driver.) Null, with an error, for
/// another.
static std::unique_ptr<clang::FrontendAction>
createAction(clang::CompilerInstance &compiler) {
  switch (compiler.getFrontendOpts().ProgramAction) {
  case clang::frontend::EmitAssembly:
    return std::make_unique<clang::EmitAssemblyAction>();
  case clang::frontend::EmitBC:
    return std::make_unique<clang::EmitBCAction>();
  case clang::frontend::EmitLLVM:
    return std::make_unique<clang::EmitLLVMAction>();
  case clang::frontend::EmitLLVMOnly:
    return std::make_unique<clang::EmitLLVMOnlyAction>();
  case clang::frontend::EmitCodeGenOnly:
    return std::make_unique<clang::EmitCodeGenOnlyAction>();
  case clang::frontend::EmitObj:
    return std::make_unique<clang::EmitObjAction>();
  case clang::frontend::GeneratePCH:
    return std::make_unique<clang::GeneratePCHAction>();
  case clang::frontend::InitOnly:
    return std::make_unique<clang::InitOnlyAction>();
  case clang::frontend::ParseSyntaxOnly:
    return std::make_unique<clang::SyntaxOnlyAction>();
  case clang::frontend::PrintPreprocessedInput:
    return std::make_unique<clang::PrintPreprocessedAction>();
  case clang::frontend::RunPreprocessorOnly:
    return std::make_unique<clang::PreprocessOnlyAction>();
  case clang::frontend::DumpTokens:
    return std::make_unique<clang::DumpTokensAction>();
  case clang::frontend::ASTDump:
    return std::make_unique<clang::ASTDumpAction>();
  case clang::frontend::DumpCompilerOptions:
    return std::make_unique<clang::DumpCompilerOptionsAction>();
  // Modules and inspection, for C++ and Objective-C builds too (RFC 0038,
  // amendment 27).
  case clang::frontend::GenerateModule:
    return std::make_unique<clang::GenerateModuleFromModuleMapAction>();
  case clang::frontend::GenerateModuleInterface:
    return std::make_unique<clang::GenerateModuleInterfaceAction>();
  case clang::frontend::GenerateReducedModuleInterface:
    return std::make_unique<clang::GenerateReducedModuleInterfaceAction>();
  case clang::frontend::GenerateHeaderUnit:
    return std::make_unique<clang::GenerateHeaderUnitAction>();
  case clang::frontend::ModuleFileInfo:
    return std::make_unique<clang::DumpModuleInfoAction>();
  case clang::frontend::VerifyPCH:
    return std::make_unique<clang::VerifyPCHAction>();
  case clang::frontend::ASTDeclList:
    return std::make_unique<clang::ASTDeclListAction>();
  case clang::frontend::ASTPrint:
    return std::make_unique<clang::ASTPrintAction>();
  case clang::frontend::ASTView:
    return std::make_unique<clang::ASTViewAction>();
  case clang::frontend::DumpRawTokens:
    return std::make_unique<clang::DumpRawTokensAction>();
  case clang::frontend::TemplightDump:
    return std::make_unique<clang::TemplightDumpAction>();
  case clang::frontend::PrintPreamble:
    return std::make_unique<clang::PrintPreambleAction>();
  case clang::frontend::PrintDependencyDirectivesSourceMinimizerOutput:
    return std::make_unique<
        clang::PrintDependencyDirectivesSourceMinimizerAction>();
  default:
    llvm::errs() << "weavec-cc: error: this job's action (static analysis, "
                    "rewriting, a plug-in) is not in weavec-cc\n";
    return nullptr;
  }
}

/// An object inside this executable, for finding it (its address only).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
static int executableAnchor = 0;

/// Whether `action` generates code, so that the guard pass runs.
static bool isCodeGenAction(clang::frontend::ActionKind action) {
  switch (action) {
  case clang::frontend::EmitAssembly:
  case clang::frontend::EmitBC:
  case clang::frontend::EmitLLVM:
  case clang::frontend::EmitLLVMOnly:
  case clang::frontend::EmitCodeGenOnly:
  case clang::frontend::EmitObj:
    return true;
  default:
    return false;
  }
}

namespace {

/// RFC 0036 §1: the unit is parsed with AddressSanitizer in its language
/// options (its macros, `__has_feature(address_sanitizer)`); at the end of
/// the unit, before the code generator's backend reads them, this takes it
/// out again, so that ASan's own instrumentation never runs.
class AsanOptionsReset final : public clang::ASTConsumer {
public:
  explicit AsanOptionsReset(clang::LangOptions &lang) : lang(lang) {}
  void HandleTranslationUnit(clang::ASTContext & /*context*/) override {
    lang.Sanitize.set(clang::SanitizerKind::Address, false);
  }

private:
  clang::LangOptions &lang;
};

/// Clang's action for the job with the unsafe-region collector running
/// beside its code generator.
class WeaveCWrapperAction final : public clang::WrapperFrontendAction {
public:
  WeaveCWrapperAction(std::unique_ptr<clang::FrontendAction> wrapped,
                      std::shared_ptr<UnsafeRegions> unsafe,
                      std::shared_ptr<SafeUnit> safe, bool unitSafe,
                      bool asanCompat)
      : WrapperFrontendAction(std::move(wrapped)), unsafe(std::move(unsafe)),
        safe(std::move(safe)), unitSafe(unitSafe), asanCompat(asanCompat) {}

protected:
  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &compiler,
                    llvm::StringRef inFile) override {
    std::vector<std::unique_ptr<clang::ASTConsumer>> consumers;
    if (unsafe)
      consumers.push_back(createUnsafeRegionCollector(compiler, unsafe));
    // RFC 0041: the rules, and the table the passes read at the end of the
    // unit.
    if (safe) {
      // RFC 0047 §6: `#pragma weavec safe` (WEAVEC_SAFE_FILE).
      addSafeFilePragma(compiler, safe);
      watchAnnotations(compiler);
      consumers.push_back(createSafeChecker(compiler, safe, unitSafe));
    }
    if (asanCompat)
      consumers.push_back(
          std::make_unique<AsanOptionsReset>(compiler.getLangOpts()));
    std::unique_ptr<clang::ASTConsumer> inner =
        WrapperFrontendAction::CreateASTConsumer(compiler, inFile);
    if (!inner)
      return nullptr;
    // The code generator last: the collector's ranges exist when it runs the
    // pass at the end of the unit.
    consumers.push_back(std::move(inner));
    return std::make_unique<clang::MultiplexConsumer>(std::move(consumers));
  }

private:
  std::shared_ptr<UnsafeRegions> unsafe;
  std::shared_ptr<SafeUnit> safe;
  bool unitSafe;
  bool asanCompat;
};

} // namespace

static void initializeTargets() {
  static const bool Initialized = [] {
    llvm::InitializeAllTargets();
    llvm::InitializeAllTargetMCs();
    llvm::InitializeAllAsmPrinters();
    llvm::InitializeAllAsmParsers();
    return true;
  }();
  (void)Initialized;
}

/// The guard pass's mode for a `-fweavec-checks` mode.
static GuardOptions::Mode guardMode(DriverOptions::Checks checks) {
  switch (checks) {
  case DriverOptions::Checks::Report:
    return GuardOptions::Mode::Report;
  case DriverOptions::Checks::Verify:
    return GuardOptions::Mode::Verify;
  default:
    return GuardOptions::Mode::Trap;
  }
}

static llvm::StringRef checksName(DriverOptions::Checks checks) {
  switch (checks) {
  case DriverOptions::Checks::Trap:
    return "trap";
  case DriverOptions::Checks::Report:
    return "report";
  case DriverOptions::Checks::Verify:
    return "verify";
  case DriverOptions::Checks::None:
    return "none";
  }
  return "trap";
}

/// The largest local, in bytes, that `weavec-cc` zero-initializes.
static constexpr unsigned ZeroInitMaxSize = 4096;

/// RFC 0035 §1: zero-initialized locals, Clang's `array-bounds` checks
/// reported through the runtime, location tracking for the reports, and
/// the guard pass. Returns the ledger the pass fills.
static std::shared_ptr<EnforcementLedger>
configureEnforcement(clang::CompilerInstance &compiler,
                     const DriverOptions &weavec,
                     std::shared_ptr<const UnsafeRegions> unsafe,
                     std::shared_ptr<const SafeUnit> safe) {
  clang::LangOptions &lang = compiler.getLangOpts();
  clang::CodeGenOptions &codegen = compiler.getCodeGenOpts();
  if (weavec.zeroInitializes()) {
    lang.setTrivialAutoVarInit(
        clang::LangOptions::TrivialAutoVarInitKind::Zero);
    // A local larger than this is not zero-initialized (unless the command
    // line set its own limit): clearing a buffer of hundreds of KiB on each
    // iteration of a loop that declares it cost a test suite 14x. RFC 0051
    // §2.3: in a safe unit every local is, whatever its size.
    if (weavec.safe)
      lang.TrivialAutoVarInitMaxSize = 0;
    else if (lang.TrivialAutoVarInitMaxSize == 0)
      lang.TrivialAutoVarInitMaxSize = ZeroInitMaxSize;
  }
  // RFC 0051 §2.2: a safe unit's arithmetic is defined in every function it
  // emits, the library code it instantiates included: signed overflow
  // wraps, a loop may run forever, a conversion from floating point
  // saturates, and nothing is assumed of an enumeration's value or a
  // virtual table's pointer.
  if (weavec.safe) {
    lang.setSignedOverflowBehavior(clang::LangOptions::SOB_Defined);
    codegen.setFiniteLoops(clang::CodeGenOptions::FiniteLoopsKind::Never);
    codegen.StrictFloatCastOverflow = false;
    codegen.StrictEnums = false;
    codegen.StrictVTablePointers = false;
    // RFC 0042 amendment 24: a struct's last array of more than one element
    // is as long as it says, and `array-bounds` compares an index with it.
    if (lang.getStrictFlexArraysLevel() ==
        clang::LangOptions::StrictFlexArraysLevelKind::Default)
      lang.setStrictFlexArraysLevel(
          clang::LangOptions::StrictFlexArraysLevelKind::OneZeroOrIncomplete);
  }
  // Lifetime markers at every optimization level, for the scopes of
  // section 3.3 (Clang emits them at -O0 for this flag only).
  codegen.SanitizeAddressUseAfterScope = true;
  // WeaveC's own kinds are added whatever the command line asks for, whose
  // kinds keep their own handlers beside them (RFC 0051 §6: a fast unit
  // compiled with a UBSan check keeps its typed allocations).
  if (!lang.Sanitize.has(clang::SanitizerKind::ArrayBounds)) {
    lang.Sanitize.set(clang::SanitizerKind::ArrayBounds, true);
    if (weavec.checks == DriverOptions::Checks::Report)
      codegen.SanitizeRecover.set(clang::SanitizerKind::ArrayBounds, true);
  }
  // RFC 0045 §2: the allocated type of each allocation call
  // (`!alloc_token`), which GuardInsert keeps from LLVM's own pass and
  // GuardExpand makes the allocation's pool; RFC 0054 §1.2: in every build,
  // where a unit that does not pool records the type with the runtime.
  lang.Sanitize.set(clang::SanitizerKind::AllocToken, true);
  // RFC 0051 §3.1: the end of a C++ function that must return a value
  // stops with `missing-return` in a safe unit (the runtime's handler);
  // C's is GuardDefine's.
  if (weavec.safe && lang.CPlusPlus)
    lang.Sanitize.set(clang::SanitizerKind::Return, true);
  if (codegen.getDebugInfo() == llvm::codegenoptions::NoDebugInfo) {
    codegen.setDebugInfo(llvm::codegenoptions::LocTrackingOnly);
    codegen.DebugColumnInfo = true;
  }
  auto ledger = std::make_shared<EnforcementLedger>();
  registerGuardPasses(codegen, GuardOptions{.mode = guardMode(weavec.checks),
                                            .unsafe = std::move(unsafe),
                                            .ledger = ledger,
                                            .colors = weavec.colors,
                                            .safe = std::move(safe),
                                            .cheapMarkers = lang.CPlusPlus});
  return ledger;
}

/// RFC 0049 §7: the driver's command line and directory, which each unit's
/// ledger records (empty for a hand-written `-cc1` line).
namespace {
struct DriverCommand {
  std::vector<std::string> arguments;
  std::string directory;
  bool cxx = false;
};
} // namespace
static DriverCommand &driverCommand() {
  static DriverCommand command;
  return command;
}

/// Writes the unit's enforcement ledger and prints its summary line.
static bool emitEnforcementLedger(const clang::CompilerInstance &compiler,
                                  const DriverOptions &weavec,
                                  const EnforcementLedger &ledger,
                                  bool partial) {
  const clang::FrontendOptions &frontend = compiler.getFrontendOpts();
  EnforcementUnit unit;
  if (!frontend.Inputs.empty() && frontend.Inputs.front().isFile())
    unit.source = frontend.Inputs.front().getFile().str();
  if (frontend.OutputFile != "-")
    unit.object = frontend.OutputFile;
  unit.target = compiler.getTargetOpts().Triple;
  unit.checks = checksName(weavec.checks).str();
  unit.zeroInit = weavec.zeroInitializes();
  unit.defined = weavec.safe;
  if (weavec.safe)
    unit.safe = weavec.safeFull ? "full" : "fast";
  unit.partial = partial;
  if (weavec.survey || weavec.check) {
    unit.command = driverCommand().arguments;
    unit.directory = driverCommand().directory;
    unit.cxx = driverCommand().cxx;
  }
  bool ok = true;
  if (!weavec.ledger.empty()) {
    std::string error;
    if (!writeEnforcementLedger(ledger, unit, weavec.ledger, error)) {
      llvm::errs() << "weavec-cc: error: " << error << '\n';
      ok = false;
    }
  }
  if (!partial && weavec.summary.value_or(!weavec.ledger.empty()))
    llvm::errs() << enforcementSummary(ledger, unit.source) << '\n';
  return ok;
}

/// RFC 0036 §5: ASan's macros for the source (`__SANITIZE_ADDRESS__`,
/// `__has_feature(address_sanitizer)`) unless a sanitizer of the command
/// line already gives them; whether it did.
static bool applyAsanCompat(clang::CompilerInstance &compiler,
                            const DriverOptions &weavec) {
  if (!weavec.enforces() || !weavec.asanCompat ||
      compiler.getLangOpts().Sanitize.hasOneOf(
          clang::SanitizerKind::Address | clang::SanitizerKind::KernelAddress |
          clang::SanitizerKind::HWAddress))
    return false;
  compiler.getLangOpts().Sanitize.set(clang::SanitizerKind::Address, true);
  // Clang predefines _FORTIFY_SOURCE=0 for ASan on Darwin (ASan intercepts
  // the C library there); WeaveC checks the fortified forms (§5.5), so the
  // SDK's own default applies unless the command line chose a level.
  clang::PreprocessorOptions &preprocessor = compiler.getPreprocessorOpts();
  const bool chosen = llvm::any_of(preprocessor.Macros, [](const auto &macro) {
    return llvm::StringRef(macro.first).starts_with("_FORTIFY_SOURCE");
  });
  if (llvm::Triple(compiler.getTargetOpts().Triple).isOSDarwin() && !chosen)
    preprocessor.addMacroUndef("_FORTIFY_SOURCE");
  return true;
}

/// RFC 0051 §4.4: a path that returns no value, a `[[noreturn]]` function
/// that returns, a format that does not match its arguments or is not a
/// literal, an object changed twice or read and changed with no order
/// between (amendment); in C, a call through a declaration without a
/// prototype.
static void promoteSafeWarnings(clang::DiagnosticsEngine &diagnostics, bool c) {
  // (In the group `uninitialized`, and about no read: a class with a `const`
  // member and no constructor.)
  const auto noConstructor = diagnostics.getIgnoreAllWarnings()
                                 ? clang::diag::Severity::Ignored
                                 : clang::diag::Severity::Warning;
  // `-w` silences what a group is mapped to as well: silence each warning by
  // itself instead (amendment 25).
  if (diagnostics.getIgnoreAllWarnings()) {
    diagnostics.setIgnoreAllWarnings(false);
    std::vector<clang::diag::kind> all;
    clang::DiagnosticIDs::getAllDiagnostics(clang::diag::Flavor::WarningOrError,
                                            all);
    for (const clang::diag::kind each : all)
      if (diagnostics.getDiagnosticIDs()->isWarningOrExtension(each) &&
          !diagnostics.getDiagnosticIDs()->isDefaultMappingAsError(each))
        diagnostics.setSeverity(each, clang::diag::Severity::Ignored, {});
  }
  // (`uninitialized`: amendment 29.)
  llvm::SmallVector<llvm::StringRef, 8> groups{
      "return-type",     "invalid-noreturn",  "format",
      "format-security", "format-nonliteral", "unsequenced",
      "uninitialized"};
  if (c)
    groups.push_back("deprecated-non-prototype");
  for (const llvm::StringRef group : groups)
    (void)diagnostics.setSeverityForGroup(clang::diag::Flavor::WarningOrError,
                                          group, clang::diag::Severity::Error);
  diagnostics.setSeverity(clang::diag::warn_no_constructor_for_refconst,
                          noConstructor, {});
}

static int runCc1Job(llvm::ArrayRef<const char *> argv, const char *argv0) {
  DriverOptions weavec;
  std::vector<const char *> cc1Args;
  for (const char *arg : argv) {
    std::string error;
    if (weavec.consume(arg, error)) {
      if (!error.empty()) {
        llvm::errs() << "weavec-cc: error: " << error << '\n';
        return 1;
      }
      continue;
    }
    cc1Args.push_back(arg);
  }

  initializeTargets();

  auto compiler = std::make_unique<clang::CompilerInstance>();
  auto diagIds = llvm::makeIntrusiveRefCnt<clang::DiagnosticIDs>();

  // Diagnostics from parsing the command line are buffered until the real
  // engine, configured by that command line, exists (as cc1_main does).
  clang::DiagnosticOptions parseDiagOptions;
  auto *buffer = new clang::TextDiagnosticBuffer;
  clang::DiagnosticsEngine parseDiags(diagIds, parseDiagOptions, buffer);
  bool success = clang::CompilerInvocation::CreateFromArgs(
      compiler->getInvocation(), cc1Args, parseDiags, argv0);

  // The driver passes -resource-dir; a hand-written cc1 line may not: the
  // toolchain's, beside this executable (RFC 0038 §6).
  clang::HeaderSearchOptions &headers = compiler->getHeaderSearchOpts();
  if (headers.UseBuiltinIncludes && headers.ResourceDir.empty())
    headers.ResourceDir = clang::GetResourcesPath(
        llvm::sys::fs::getMainExecutable(argv0, &executableAnchor));

  compiler->createDiagnostics();
  if (!compiler->hasDiagnostics())
    return 1;
  // RFC 0059 §4: `weavec check` prints what a compile says, once every unit
  // has said it.
  DiagnosticCollector collector;
  if (weavec.check)
    compiler->getDiagnostics().setClient(&collector, /*ShouldOwnClient=*/false);
  buffer->FlushDiagnostics(compiler->getDiagnostics());
  if (!success) {
    if (weavec.check) {
      EnforcementLedger ledger;
      std::vector<RuleError> none;
      ledger.diagnostics = collector.settle(none);
      std::ignore = emitEnforcementLedger(*compiler, weavec, ledger,
                                          /*partial=*/true);
    }
    return 1;
  }
  // RFC 0057 §3.1: the contracts' headers, in every unit of C or C++ that
  // is preprocessed here, after the command line's own `-include` files.
  if (weavec.enabled && !weavec.contracts.empty()) {
    const auto &inputs = compiler->getFrontendOpts().Inputs;
    const bool source = llvm::all_of(inputs, [](const auto &input) {
      const clang::InputKind kind = input.getKind();
      return !kind.isPreprocessed() &&
             kind.getFormat() == clang::InputKind::Source &&
             (kind.getLanguage() == clang::Language::C ||
              kind.getLanguage() == clang::Language::CXX);
    });
    if (source && !inputs.empty())
      for (const std::string &header : weavec.contracts)
        compiler->getPreprocessorOpts().Includes.push_back(header);
  }
  // RFC 0051 §4.4 (D5): four of Clang's warnings are errors in a safe unit,
  // under Clang's own names and words.
  if (weavec.enabled && weavec.safe)
    promoteSafeWarnings(compiler->getDiagnostics(),
                        !compiler->getLangOpts().CPlusPlus);
  // RFC 0059 amendment 14: which functions end the program.
  if (weavec.check)
    (void)compiler->getDiagnostics().setSeverityForGroup(
        clang::diag::Flavor::WarningOrError, "missing-noreturn",
        clang::diag::Severity::Warning);
  // RFC 0048 §1: a cc1 line that did not choose a safe unit's mode.
  weavec.defaultSafeChecks(compiler->getCodeGenOpts().OptimizationLevel > 0);

  // A guard's fast path is a shadow load and a branch to its partial-
  // granule check. AArch64's conditional compares fold the two into one
  // dependent chain on every access, which costs more than the branch it
  // saves (an interpreter's loop: 2.68x against 2.35x); a later -mllvm option
  // of the user's wins.
  std::vector<std::string> &llvmArgs = compiler->getFrontendOpts().LLVMArgs;
  if (weavec.enabled && weavec.checks != DriverOptions::Checks::None &&
      llvm::Triple(compiler->getTargetOpts().Triple).isAArch64())
    llvmArgs.insert(llvmArgs.begin(), "-aarch64-enable-ccmp=false");
  // RFC 0051 amendment 31: where the optimizer proved that nothing goes on, a
  // trap, as on Darwin: never the code of the next function.
  if (weavec.enabled && weavec.checks != DriverOptions::Checks::None)
    llvmArgs.insert(llvmArgs.begin(),
                    {"-trap-unreachable", "-no-trap-after-noreturn"});

  if (!compiler->getFrontendOpts().LLVMArgs.empty()) {
    std::vector<const char *> args{"weavec-cc (LLVM option parsing)"};
    for (const std::string &arg : compiler->getFrontendOpts().LLVMArgs)
      args.push_back(arg.c_str());
    llvm::cl::ParseCommandLineOptions(static_cast<int>(args.size()),
                                      args.data());
  }

  // WeaveC guards C and C++ (RFC 0039 §1). Anything else is Clang's alone.
  const clang::LangOptions &lang = compiler->getLangOpts();
  std::unique_ptr<clang::FrontendAction> inner = createAction(*compiler);
  if (!inner)
    return 1;
  if (!weavec.enabled || lang.ObjC || lang.OpenCL || lang.CUDA)
    return compiler->ExecuteAction(*inner) ? 0 : 1;
  if (inner->usesPreprocessorOnly()) {
    // The same macros as the compile that follows (ccache's preprocessor
    // mode, Autoconf's CPP checks).
    (void)applyAsanCompat(*compiler, weavec);
    return compiler->ExecuteAction(*inner) ? 0 : 1;
  }

  const bool codegen =
      isCodeGenAction(compiler->getFrontendOpts().ProgramAction);
  std::shared_ptr<UnsafeRegions> unsafe;
  std::shared_ptr<EnforcementLedger> ledger;
  // RFC 0041 §10: the rules run whenever WeaveC does, without the runtime
  // too, so that an agent can iterate on them with -fsyntax-only.
  auto safe = std::make_shared<SafeUnit>();
  safe->full = weavec.safeFull;
  safe->foundBounds = weavec.foundBounds;
  safe->annotates = weavec.enforces() && codegen;
  safe->fast = safe->annotates && weavec.fastSafe();
  safe->cxx = lang.CPlusPlus;
  safe->survey = weavec.survey;
  safe->check = weavec.check;
  safe->defined = weavec.safe;
  // RFC 0041 amendment 29: advice of Clang's that is a rule of safe code.
  if (weavec.safe || weavec.survey)
    collectMissingFormats(compiler->getDiagnostics(), *safe);
  // RFC 0049 §5: the declarations other units want facts about.
  if (!weavec.fixWants.empty())
    if (auto wants = llvm::MemoryBuffer::getFile(weavec.fixWants))
      for (llvm::StringRef line : llvm::split((*wants)->getBuffer(), '\n'))
        if (!line.trim().empty())
          safe->wants.push_back(line.trim().str());
  if (safe->annotates) {
    unsafe = std::make_shared<UnsafeRegions>();
    ledger = configureEnforcement(*compiler, weavec, unsafe, safe);
  } else if (weavec.enforces()) {
    // RFC 0054 §1.2: a precompiled header is used with the options the
    // compiles that read it have, the allocations' types among them.
    compiler->getLangOpts().Sanitize.set(clang::SanitizerKind::AllocToken,
                                         true);
  }
  // Only code generation takes ASan out at the end of the unit: a
  // precompiled header or module keeps it in its options, as the compiles
  // that read it have it.
  const bool asanCompat = applyAsanCompat(*compiler, weavec) && codegen;
  WeaveCWrapperAction action(std::move(inner), unsafe, safe, weavec.safe,
                             asanCompat);
  success = compiler->ExecuteAction(action);
  // RFC 0049 §7: a unit that did not reach code generation (-fsyntax-only,
  // or an error) still writes the checker's part of its ledger.
  const bool full = success && ledger;
  if (full || (!weavec.ledger.empty() && weavec.enabled)) {
    EnforcementLedger partialLedger;
    EnforcementLedger &target = full ? *ledger : partialLedger;
    for (const SafeUnit::Definition &definition : safe->definitions)
      target.functions.push_back(
          {.function = definition.name,
           .tier = definition.tier,
           .file = definition.file,
           .line = definition.line,
           .owns = definition.owns,
           .starts = definition.starts,
           .locks = definition.locks,
           .sends = definition.sends,
           .handlers = definition.handlers,
           .surveyed = safe->survey && definition.tier == "guarded",
           .adapter = definition.adapter});
    target.errors = std::move(safe->errors);
    target.evidence = std::move(safe->evidence);
    target.found = safe->boundsFound;
    target.foreign = safe->foreign;
    target.expects = safe->expects;
    target.uncrossed = safe->uncrossed;
    target.unchecked = safe->unchecked;
    target.defines = safe->definedGlobals;
    target.files = std::move(safe->files);
    target.safeFile = safe->safeSource;
    if (weavec.check) {
      target.diagnostics = collector.settle(target.errors);
      target.definitions = std::move(safe->definitionRecord);
      target.files.clear();
      if (compiler->hasSourceManager())
        listFiles(compiler->getSourceManager(), target.files, &target.system);
    }
    for (const SafeUnit::Field &field : safe->fields)
      target.fields.push_back({.record = field.record,
                               .field = field.field,
                               .kind = field.kind,
                               .file = field.file,
                               .line = field.line,
                               .sendable = field.sendable,
                               .shareable = field.shareable});
    for (const SafeUnit::InPlace &global : safe->inPlace)
      target.fields.push_back({.record = global.function,
                               .field = global.global,
                               .kind = "global",
                               .file = global.file,
                               .line = global.line,
                               .sendable = false,
                               .shareable = false});
    success =
        emitEnforcementLedger(*compiler, weavec, target, !full) && success;
  }
  return success ? 0 : 1;
}

//===----------------------------------------------------------------------===//
// The driver
//===----------------------------------------------------------------------===//

/// RFC 0041 amendment 35: whether `path` is a file that a build system writes
/// to find out what the compiler can do, and not one of the program: Autoconf's
/// `conftest.c`, and what CMake and Meson compile in directories of their own.
static bool isProbe(llvm::StringRef path) {
  if (llvm::sys::path::stem(path) == "conftest")
    return true;
  const std::string normal = llvm::sys::path::convert_to_slash(path);
  return llvm::any_of(
      std::array<llvm::StringRef, 3>{"/CMakeFiles/CMakeScratch/",
                                     "/CMakeFiles/CMakeTmp/",
                                     "/meson-private/"},
      [&](llvm::StringRef each) {
        return llvm::StringRef(normal).contains(each);
      });
}

static bool looksLikeSource(llvm::StringRef arg) {
  if (arg.starts_with("-"))
    return false;
  const llvm::StringRef ext = llvm::sys::path::extension(arg);
  if (ext.empty())
    return false;
  const clang::driver::types::ID type =
      clang::driver::types::lookupTypeForExtension(ext.drop_front());
  return type != clang::driver::types::TY_INVALID &&
         clang::driver::types::isSrcFile(type);
}

/// Whether `arg` is an assembly source (`.s`, `.S`, `.sx`), which Clang's
/// integrated assembler (`-cc1as`, a tool Clang does not ship as a library)
/// would assemble.
static bool looksLikeAssembly(llvm::StringRef arg) {
  if (arg.starts_with("-"))
    return false;
  const llvm::StringRef ext = llvm::sys::path::extension(arg);
  return ext == ".s" || ext == ".S" || ext == ".sx";
}

static void printVersion(llvm::raw_ostream &os) {
  os << "weavec-cc version " << WEAVEC_VERSION_STRING << " ("
     << WEAVEC_GIT_REVISION;
  if (WEAVEC_GIT_DIRTY)
    os << "-dirty";
  os << ")\n  built with LLVM " << WEAVEC_LLVM_VERSION_STRING << "\n"
     << "  runtime ABI " << WEAVEC_RUNTIME_ABI << ", for "
     << llvm::sys::getProcessTriple() << "\n";
}

/// Whether a source of `type` is guarded: C and C++ (RFC 0039 §1), not
/// Objective-C, OpenCL or CUDA.
static bool isGuardedType(clang::driver::types::ID type) {
  using namespace clang::driver::types;
  return type == TY_C || type == TY_PP_C || type == TY_CXX ||
         type == TY_PP_CXX || type == TY_CXXModule || type == TY_PP_CXXModule;
}

/// Whether `arg` is a C++ source by its extension.
static bool looksLikeCxxSource(llvm::StringRef arg) {
  if (arg.starts_with("-"))
    return false;
  const llvm::StringRef ext = llvm::sys::path::extension(arg);
  if (ext.empty())
    return false;
  const clang::driver::types::ID type =
      clang::driver::types::lookupTypeForExtension(ext.drop_front());
  return type != clang::driver::types::TY_INVALID &&
         clang::driver::types::isCXX(type) &&
         !clang::driver::types::isObjC(type);
}

/// The ledgers one invocation writes: one per compile job of a C or C++
/// source.
static std::size_t countLedgers(const clang::driver::Compilation &compilation) {
  std::size_t count = 0;
  for (const clang::driver::Command &job : compilation.getJobs()) {
    const clang::driver::Action::ActionClass kind = job.getSource().getKind();
    if (job.getArguments().empty() ||
        llvm::StringRef(job.getArguments().front()) != "-cc1" ||
        kind == clang::driver::Action::PreprocessJobClass ||
        kind == clang::driver::Action::PrecompileJobClass)
      continue;
    if (llvm::any_of(job.getInputInfos(),
                     [](const clang::driver::InputInfo &input) {
                       return isGuardedType(input.getType());
                     }))
      ++count;
  }
  return count;
}

/// RFC 0033 §10, RFC 0038 amendment 22: the driver names
/// `<weavec-cc>/../lib/libLTO.dylib`, which a toolchain carries (LLVM's,
/// which reads the bitcode weavec-cc writes); a tree without one links with
/// the linker's own.
static void replaceMissingLtoLibrary(clang::driver::Compilation &compilation) {
  for (clang::driver::Command &job : compilation.getJobs()) {
    if (job.getSource().getKind() != clang::driver::Action::LinkJobClass)
      continue;
    const llvm::opt::ArgStringList &old = job.getArguments();
    llvm::opt::ArgStringList args;
    bool changed = false;
    for (std::size_t i = 0; i < old.size(); ++i) {
      if (llvm::StringRef(old[i]) == "-lto_library" && i + 1 < old.size() &&
          !llvm::sys::fs::exists(old[i + 1])) {
        changed = true;
        ++i;
        continue;
      }
      args.push_back(old[i]);
    }
    if (changed)
      job.replaceArguments(args);
  }
}

/// RFC 0035 §7: why the build cannot use the runtime, from the command line
/// alone; empty when it can.
static std::string runtimeObstacle(llvm::ArrayRef<const char *> args) {
  std::string triple = llvm::sys::getDefaultTargetTriple();
  for (std::size_t i = 1; i < args.size(); ++i) {
    llvm::StringRef arg = args[i];
    if (arg == "-ffreestanding")
      return "-ffreestanding has no hosted C library";
    if (arg == "-nostdlib" || arg == "-nodefaultlibs" || arg == "-nolibc")
      return arg.str() + " links no C library";
    if (arg.starts_with("-fsanitize=")) {
      llvm::SmallVector<llvm::StringRef, 8> kinds;
      arg.drop_front(sizeof("-fsanitize=") - 1).split(kinds, ',');
      for (const llvm::StringRef kind : kinds)
        if (kind == "address" || kind == "hwaddress" || kind == "memory" ||
            kind == "thread" || kind == "leak" || kind == "kernel-address")
          return "-fsanitize=" + kind.str() + " replaces the allocator";
    }
    if (arg.consume_front("--target="))
      triple = arg.str();
    else if ((arg == "-target" || arg == "--target") && i + 1 < args.size())
      triple = args[++i];
  }
  const llvm::Triple target(llvm::Triple::normalize(triple));
  if (!target.isArch64Bit() || !(target.isOSDarwin() || target.isOSLinux()))
    return "the runtime supports 64-bit Darwin and Linux targets";
  return {};
}

/// RFC 0051 §4.5: the first flag of a compile with `-fweavec-safe` that
/// lets the optimizer assume what a safe unit does not check, where no
/// later flag takes it back; empty for none.
static std::string assumingFlag(llvm::ArrayRef<const char *> args,
                                const DriverOptions &weavec) {
  if (!weavec.zeroInit.value_or(true))
    return "-fno-weavec-zero-init";
  struct Assumes {
    llvm::StringLiteral flag;
    /// The flags after which it no longer holds.
    std::array<llvm::StringLiteral, 3> undone;
  };
  static constexpr std::array<Assumes, 9> Flags{{
      {.flag = "-ffast-math", .undone = {"-fno-fast-math", "", ""}},
      {.flag = "-Ofast", .undone = {"", "", ""}},
      {.flag = "-ffinite-math-only",
       .undone = {"-fno-finite-math-only", "-fno-fast-math", ""}},
      {.flag = "-fstrict-enums", .undone = {"-fno-strict-enums", "", ""}},
      {.flag = "-fstrict-vtable-pointers",
       .undone = {"-fno-strict-vtable-pointers", "", ""}},
      {.flag = "-ffinite-loops", .undone = {"-fno-finite-loops", "", ""}},
      {.flag = "-fstrict-overflow",
       .undone = {"-fno-strict-overflow", "-fwrapv", ""}},
      {.flag = "-fno-wrapv", .undone = {"-fwrapv", "-fno-strict-overflow", ""}},
      {.flag = "-fstrict-float-cast-overflow",
       .undone = {"-fno-strict-float-cast-overflow", "", ""}},
  }};
  for (const Assumes &assumes : Flags) {
    bool on = false;
    for (const char *arg : args.drop_front()) {
      const llvm::StringRef text(arg);
      if (text == assumes.flag)
        on = true;
      else if (llvm::is_contained(assumes.undone, text) ||
               (assumes.flag == "-Ofast" && text.starts_with("-O")))
        on = false;
    }
    if (on)
      return assumes.flag.str();
  }
  return {};
}

/// Whether the command line defines or undefines one of `macros` (`-DM`,
/// `-DM=v`, `-UM`, `-D M`).
static bool choosesMacro(llvm::ArrayRef<const char *> args,
                         llvm::ArrayRef<llvm::StringRef> macros) {
  const auto names = [&](llvm::StringRef definition) {
    const llvm::StringRef name = definition.split('=').first;
    return llvm::is_contained(macros, name);
  };
  for (std::size_t i = 1; i < args.size(); ++i) {
    const llvm::StringRef arg = args[i];
    if ((arg == "-D" || arg == "-U") && i + 1 < args.size()) {
      if (names(args[++i]))
        return true;
    } else if ((arg.starts_with("-D") || arg.starts_with("-U")) &&
               names(arg.drop_front(2))) {
      return true;
    }
  }
  return false;
}

/// RFC 0036 §1 and RFC 0039 §1: the macros that turn on the libraries' own
/// checks, unless the command line chooses them itself.
///
///   _FORTIFY_SOURCE=3   a glibc target and an optimizing compile (glibc
///                       fortifies only then, and warns otherwise), so that
///                       the fortified forms pass object sizes
///   _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST, _GLIBCXX_ASSERTIONS
///                       a compile of C++: the C++ libraries' bounds checks
///   _GLIBCXX_SANITIZE_VECTOR=1
///                       a compile of C++: libstdc++'s vector annotations
///   __SANITIZER_DISABLE_CONTAINER_OVERFLOW__
///                       a fast safe unit (RFC 0045 §9) in place of the
///                       last: no container annotations
/// Whether a compile's command line optimizes: its last `-O` is not `-O0`.
static bool optimizes(llvm::ArrayRef<const char *> args) {
  bool optimizing = false;
  for (const char *arg : args.drop_front())
    if (llvm::StringRef(arg).starts_with("-O"))
      optimizing = llvm::StringRef(arg) != "-O0";
  return optimizing;
}

static std::vector<std::string>
wantsLibraryChecks(llvm::ArrayRef<const char *> args, bool cxx, bool fast) {
  std::string triple = llvm::sys::getDefaultTargetTriple();
  const bool optimizing = optimizes(args);
  for (std::size_t i = 1; i < args.size(); ++i) {
    llvm::StringRef arg = args[i];
    if (arg.consume_front("--target="))
      triple = arg.str();
    else if ((arg == "-target" || arg == "--target") && i + 1 < args.size())
      triple = args[++i];
  }
  std::vector<std::string> macros;
  const llvm::Triple target(llvm::Triple::normalize(triple));
  if (optimizing && target.isOSLinux() && target.isGNUEnvironment() &&
      !choosesMacro(args, {"_FORTIFY_SOURCE"}))
    macros.emplace_back("_FORTIFY_SOURCE=3");
  if (cxx && !choosesMacro(args, {"_LIBCPP_HARDENING_MODE",
                                  "_GLIBCXX_ASSERTIONS", "_GLIBCXX_DEBUG"})) {
    macros.emplace_back("_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST");
    macros.emplace_back("_GLIBCXX_ASSERTIONS");
  }
  // RFC 0039 §5: libstdc++ annotates a vector's storage only when asked
  // (libc++ does under __has_feature(address_sanitizer) alone).
  if (cxx && fast)
    macros.emplace_back("__SANITIZER_DISABLE_CONTAINER_OVERFLOW__");
  else if (cxx && !choosesMacro(args, {"_GLIBCXX_SANITIZE_VECTOR"}))
    macros.emplace_back("_GLIBCXX_SANITIZE_VECTOR=1");
  return macros;
}

/// RFC 0039 §1: whether the driver runs as `weavec-c++` (Clang's `g++`
/// mode), by the name it was invoked by or `--driver-mode=`.
/// RFC 0040 §4.5, §8: what a report's stacks need of an enforcing
/// compile: line tables unless the command line asks for debug information
/// or ends in -g0; the locals' names for the frame descriptors; frame
/// pointers on x86-64 Linux, the one target whose default omits them.
static std::vector<const char *>
reportFlags(llvm::ArrayRef<const char *> args) {
  std::vector<const char *> flags;
  bool debug = false;
  bool names = false;
  bool omits = false;
  const std::string host = llvm::sys::getDefaultTargetTriple();
  llvm::StringRef target = host;
  for (std::size_t i = 1; i < args.size(); ++i) {
    const llvm::StringRef arg = args[i];
    if (arg.starts_with("-g") && arg != "-gsplit-dwarf" &&
        !arg.starts_with("-gno-") && !arg.starts_with("-gz") &&
        !arg.starts_with("-gcolumn") && !arg.starts_with("-gpubnames"))
      debug = true;
    else if (arg == "-fdiscard-value-names" ||
             arg == "-fno-discard-value-names")
      names = true;
    else if (arg == "-fomit-frame-pointer" || arg == "-fno-omit-frame-pointer")
      omits = true;
    else if (arg.starts_with("--target="))
      target = arg.drop_front(9);
    else if ((arg == "-target" || arg == "--target") && i + 1 < args.size())
      target = args[i + 1];
  }
  if (!debug)
    flags.push_back("-gline-tables-only");
  if (!names)
    flags.push_back("-fno-discard-value-names");
  const llvm::Triple triple(llvm::Triple::normalize(target));
  if (!omits && triple.getArch() == llvm::Triple::x86_64 && triple.isOSLinux())
    flags.push_back("-fno-omit-frame-pointer");
  return flags;
}

static bool cxxDriverMode(llvm::ArrayRef<const char *> argv) {
  bool cxx = llvm::sys::path::stem(argv[0]).ends_with("++");
  for (const char *arg : argv.drop_front()) {
    llvm::StringRef mode = arg;
    if (mode.consume_front("--driver-mode="))
      cxx = mode == "g++";
  }
  return cxx;
}

/// Whether the command line compiles C++: in C++ mode, or a source that is
/// C++ by `-x` or, without one, by its extension.
static bool compilesCxx(llvm::ArrayRef<const char *> args, bool cxxMode) {
  if (cxxMode)
    return true;
  llvm::StringRef language;
  for (std::size_t i = 1; i < args.size(); ++i) {
    llvm::StringRef arg = args[i];
    if (arg == "-x" && i + 1 < args.size()) {
      language = args[++i];
      continue;
    }
    if (arg.consume_front("-x")) {
      language = arg;
      continue;
    }
    if (language.empty() || language == "none"
            ? looksLikeCxxSource(arg)
            : language.starts_with("c++") && !arg.starts_with("-"))
      return true;
  }
  return false;
}

/// RFC 0038 amendment 23: the rpath a link records by default, the runtime's
/// directory, or what its `default-rpath` file says: a package whose tree
/// lives under a versioned path (Homebrew's Cellar) names its stable one.
static std::string defaultRpath(llvm::StringRef directory) {
  llvm::SmallString<256> file(directory);
  llvm::sys::path::append(file, "default-rpath");
  if (llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> text =
          llvm::MemoryBuffer::getFile(file)) {
    const llvm::StringRef line = (*text)->getBuffer().split('\n').first.trim();
    if (!line.empty())
      return line.str();
  }
  return directory.str();
}

/// Whether the command line links a static program (`-static`,
/// `-static-pie`).
static bool linksStatically(llvm::ArrayRef<const char *> args) {
  return llvm::any_of(args.drop_front(), [](const char *arg) {
    const llvm::StringRef text(arg);
    return text == "-static" || text == "-static-pie";
  });
}

/// RFC 0038 §1: adds the runtime's library to every link job, before the
/// first library on its line, so that the image depends on it before the C
/// library and the loader gives the process one runtime:
///
///   Darwin  <rt>/libweavec_rt.dylib, -rpath <rt>, <rt>/libweavec_rt.a
///   Linux   <rt>/libweavec_rt.so (soname libweavec_rt.so.<abi>), -rpath
///           <rt>, <rt>/libweavec_rt.a and -lpthread; a static program
///           takes libweavec_rt.a alone, and a static C++ program the
///           --wrap options of the unwinding interposers (RFC 0039 §3)
///
/// `<rt>` is the toolchain's runtime directory, and the rpath what
/// -fweavec-rpath says. The library is host code, so it is added only when
/// the link targets the host.
static bool addRuntimeLibraries(clang::driver::Compilation &compilation,
                                const char *argv0, void *mainAddress,
                                const DriverOptions &weavec, bool linkStatic) {
  const llvm::Triple target = compilation.getDefaultToolChain().getTriple();
  const llvm::Triple host(llvm::sys::getProcessTriple());
  if (target.getArch() != host.getArch() || target.getOS() != host.getOS())
    return true;
  const bool archive = linkStatic && !target.isOSDarwin();
  const char *name = "libweavec_rt.so";
  if (target.isOSDarwin())
    name = "libweavec_rt.dylib";
  else if (archive)
    name = "libweavec_rt.a";
  const std::string runtime = findRuntimeLibrary(argv0, mainAddress, name);
  if (runtime.empty()) {
    llvm::errs() << "weavec-cc: error: cannot find the WeaveC runtime (" << name
                 << "), which an enforcing link carries "
                    "(-fweavec-checks=none builds without it)\n";
    return false;
  }
  const auto owned = [&compilation](const std::string &text) {
    return compilation.getArgs().MakeArgString(text);
  };
  const std::string rpath = weavec.rpath.value_or(
      defaultRpath(llvm::sys::path::parent_path(runtime)));
  // After the shared library, its archive: no member is taken, since the
  // library defines every entry point, but a build system that copies a C
  // compiler's implicit libraries into another language's link (CMake's
  // mixed C and C++ targets, linked by c++) finds it there, and that program
  // carries the runtime itself.
  const std::string fallback =
      archive ? std::string()
              : findRuntimeLibrary(argv0, mainAddress, "libweavec_rt.a");
  for (clang::driver::Command &job : compilation.getJobs()) {
    if (job.getSource().getKind() != clang::driver::Action::LinkJobClass)
      continue;
    const llvm::opt::ArgStringList &old = job.getArguments();
    // A relocatable link (`-r`) makes an object, not an image.
    if (llvm::is_contained(old, llvm::StringRef("-r")))
      continue;
    // The first library of the line: `-l<name>`, which Darwin's
    // `-lto_library <path>` is not.
    const auto *const firstLibrary = llvm::find_if(old, [](const char *arg) {
      const llvm::StringRef text(arg);
      return text.starts_with("-l") && text != "-lto_library";
    });
    // The archive must not be loaded whole, or the image would carry a
    // second runtime (RFC 0038, amendment 20): outside an ELF line's
    // --whole-archive, and not at all under ld64's -all_load.
    bool whole = false;
    for (const char *arg : llvm::make_range(old.begin(), firstLibrary)) {
      const llvm::StringRef text = llvm::StringRef(arg).ltrim('-');
      if (text == "whole-archive" || text == "no-whole-archive")
        whole = text == "whole-archive";
    }
    const bool loadsAll = llvm::is_contained(old, llvm::StringRef("-all_load"));
    llvm::opt::ArgStringList added;
    added.push_back(owned(runtime));
    if (!archive && !rpath.empty()) {
      added.push_back("-rpath");
      added.push_back(owned(rpath));
    }
    if (!fallback.empty() && !loadsAll) {
      if (whole)
        added.push_back("--no-whole-archive");
      added.push_back(owned(fallback));
      if (whole)
        added.push_back("--whole-archive");
    }
    if (target.isOSLinux() && !target.isAndroid())
      added.push_back("-lpthread");
    // RFC 0039 §3: a static C++ program reaches the runtime's unwinding
    // interposers through the linker's --wrap; amendment 18: and links the
    // C++ library's functions that a failed `new` calls, which the runtime
    // references weakly (a weak reference takes no member of an archive).
    const bool libstdcxx = llvm::is_contained(old, llvm::StringRef("-lstdc++"));
    if (archive &&
        (libstdcxx || llvm::is_contained(old, llvm::StringRef("-lc++"))))
      for (const char *wrapped :
           {"--wrap=_Unwind_RaiseException", "--wrap=_Unwind_Resume_or_Rethrow",
            "--wrap=__cxa_begin_catch", "-u", "__wrap__Unwind_RaiseException",
            "-u", "_ZSt15get_new_handlerv", "-u",
            libstdcxx ? "_ZSt17__throw_bad_allocv"
                      : "_ZNSt3__117__throw_bad_allocEv"})
        added.push_back(wrapped);
    llvm::opt::ArgStringList args(old.begin(), firstLibrary);
    args.append(added.begin(), added.end());
    args.append(firstLibrary, old.end());
    job.replaceArguments(args);
  }
  return true;
}

/// RFC 0057 §7.2: the libraries a link names with `-l` that the command
/// line's own `-L` directories hold, as the linker would find them (a
/// directory's shared library before its archive, but in a static link):
/// they may be code WeaveC compiled. One the toolchain's directories hold
/// is the system's, and foreign.
static std::vector<std::string>
namedLibraries(llvm::ArrayRef<const char *> args, const llvm::Triple &target,
               bool linkStatic) {
  std::vector<std::string> directories;
  std::vector<std::string> names;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const llvm::StringRef arg(args[i]);
    if (arg == "-L" || arg == "-l") {
      if (i + 1 < args.size())
        (arg == "-L" ? directories : names).emplace_back(args[++i]);
    } else if (arg.starts_with("-L")) {
      directories.push_back(arg.drop_front(2).str());
    } else if (arg.starts_with("-l") && arg != "-lto_library") {
      names.push_back(arg.drop_front(2).str());
    }
  }
  std::vector<std::string> found;
  for (const std::string &name : names) {
    std::vector<std::string> files;
    if (llvm::StringRef(name).starts_with(":")) {
      files.push_back(name.substr(1));
    } else {
      if (!linkStatic || target.isOSDarwin()) {
        if (target.isOSDarwin()) {
          files.push_back("lib" + name + ".dylib");
          files.push_back("lib" + name + ".tbd");
        }
        files.push_back("lib" + name + ".so");
      }
      files.push_back("lib" + name + ".a");
    }
    bool settled = false;
    for (const std::string &directory : directories) {
      for (const std::string &file : files) {
        llvm::SmallString<256> path(directory);
        llvm::sys::path::append(path, file);
        if (!llvm::sys::fs::exists(path))
          continue;
        // (A text stub names a system library's symbols: foreign.)
        if (!llvm::StringRef(file).ends_with(".tbd"))
          found.emplace_back(path.str());
        settled = true;
        break;
      }
      if (settled)
        break;
    }
  }
  return found;
}

/// A relocatable ELF object of one section with `contents` (and an empty
/// `.note.GNU-stack`, so that the image's stack stays non-executable), for
/// the 64-bit little-endian targets whose objects need no flags; empty for
/// another target.
static std::string elfObject(const llvm::Triple &target, llvm::StringRef name,
                             std::uint32_t type, std::uint64_t flags,
                             llvm::StringRef contents) {
  if (!target.isOSBinFormatELF() || !target.isLittleEndian() ||
      (target.getArch() != llvm::Triple::x86_64 &&
       target.getArch() != llvm::Triple::aarch64))
    return {};
  std::string bytes;
  const auto put = [&bytes](std::uint64_t value, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
      bytes.push_back(static_cast<char>((value >> (8 * i)) & 0xFFU));
  };
  std::string names(1, '\0');
  const auto named = [&names](llvm::StringRef text) {
    const auto at = static_cast<std::uint32_t>(names.size());
    names += text;
    names.push_back('\0');
    return at;
  };
  const std::uint32_t own = named(name);
  const std::uint32_t stack = named(".note.GNU-stack");
  const std::uint32_t strings = named(".shstrtab");
  constexpr std::uint64_t Header = 64;
  const std::uint64_t contentsAt = Header;
  const std::uint64_t namesAt = contentsAt + contents.size();
  const std::uint64_t sectionsAt = (namesAt + names.size() + 7) & ~7ULL;
  bytes.append("\x7f"
               "ELF\2\1\1",
               7);
  bytes.append(9, '\0');
  put(1, 2); // ET_REL
  put(target.getArch() == llvm::Triple::x86_64 ? 62 : 183, 2);
  put(1, 4);
  put(0, 8);
  put(0, 8);
  put(sectionsAt, 8);
  put(0, 4);
  put(Header, 2);
  put(0, 2);
  put(0, 2);
  put(64, 2);
  put(4, 2);
  put(3, 2);
  bytes += contents;
  bytes += names;
  bytes.resize(sectionsAt, '\0');
  const auto section = [&](std::uint32_t label, std::uint32_t kind,
                           std::uint64_t sectionFlags, std::uint64_t offset,
                           std::uint64_t size, std::uint64_t align) {
    put(label, 4);
    put(kind, 4);
    put(sectionFlags, 8);
    put(0, 8);
    put(offset, 8);
    put(size, 8);
    put(0, 4);
    put(0, 4);
    put(align, 8);
    put(0, 8);
  };
  section(0, 0, 0, 0, 0, 0);
  section(own, type, flags, contentsAt, contents.size(), 4);
  section(stack, 1 /*SHT_PROGBITS*/, 0, namesAt, 0, 1);
  section(strings, 3 /*SHT_STRTAB*/, 0, namesAt, names.size(), 1);
  return bytes;
}

/// A temporary file of the compilation with `bytes`, or null.
static const char *temporaryFile(clang::driver::Compilation &compilation,
                                 llvm::StringRef suffix,
                                 llvm::StringRef bytes) {
  llvm::SmallString<128> path;
  int descriptor = -1;
  if (llvm::sys::fs::createTemporaryFile("weavec-link", suffix, descriptor,
                                         path))
    return nullptr;
  {
    llvm::raw_fd_ostream out(descriptor, /*shouldClose=*/true);
    out << bytes;
  }
  return compilation.addTempFile(
      compilation.getArgs().MakeArgString(path.str()));
}

/// RFC 0057 §7.3: the mark of an image whose every object carries a
/// record, as arguments for its link: on Darwin a section of its own (an
/// empty one with Apple's linker, which needs no file and so costs the
/// link nothing: the image's dependency on the runtime's library already
/// says the ABI; with another linker, one made from a file that holds the
/// ABI), on ELF an object that holds a note. Empty where it cannot be
/// made: the image is then foreign to another's safe code, which reaches
/// it through contracts.
static llvm::opt::ArgStringList
imageMark(clang::driver::Compilation &compilation, const llvm::Triple &target) {
  llvm::opt::ArgStringList added;
  std::string abi;
  for (unsigned i = 0; i < 4; ++i)
    abi.push_back(static_cast<char>(
        (static_cast<std::uint32_t>(WEAVEC_RUNTIME_ABI) >> (8 * i)) & 0xFFU));
  if (target.isOSDarwin()) {
    const llvm::opt::ArgList &arguments = compilation.getArgs();
    if (!arguments.hasArg(clang::options::OPT_fuse_ld_EQ,
                          clang::options::OPT_ld_path_EQ)) {
      added.push_back("-add_empty_section");
      added.push_back(arguments.MakeArgString(ImageMarkSegmentMachO));
      added.push_back(arguments.MakeArgString(ImageMarkSectionMachO));
      return added;
    }
    if (const char *file = temporaryFile(compilation, "bin", abi)) {
      added.push_back("-sectcreate");
      added.push_back(arguments.MakeArgString(ImageMarkSegmentMachO));
      added.push_back(arguments.MakeArgString(ImageMarkSectionMachO));
      added.push_back(file);
    }
    return added;
  }
  // A note of the owner `WeaveC`, type 1, whose description is the ABI.
  std::string note;
  note.append("\7\0\0\0\4\0\0\0\1\0\0\0WeaveC\0\0", 20);
  note += abi;
  const std::string object = elfObject(target, ImageMarkSectionELF,
                                       7 /*SHT_NOTE*/, 2 /*SHF_ALLOC*/, note);
  if (!object.empty())
    if (const char *file = temporaryFile(compilation, "o", object))
      added.push_back(file);
  return added;
}

/// RFC 0057 (amendment): what a partial link (`-r`) is given so that its
/// object says what its inputs did. Mach-O's linker drops the inputs'
/// records, so the object gets them joined, in a section made from a
/// file; ELF's joins them itself. Where an input carries no record, the
/// object gets one more record that says so: its definitions are then not
/// taken for WeaveC's.
static llvm::opt::ArgStringList
partialRecords(clang::driver::Compilation &compilation,
               const llvm::Triple &target, const LinkRead &read) {
  llvm::opt::ArgStringList added;
  const bool mixed = !read.foreign.whole;
  if (target.isOSDarwin()) {
    const std::string records =
        read.joined + (mixed ? mixedRecord() : std::string());
    if (records.empty())
      return added;
    if (const char *file = temporaryFile(compilation, "bin", records)) {
      added.push_back("-sectcreate");
      added.push_back("__DWARF");
      added.push_back(
          compilation.getArgs().MakeArgString(DefinitionsSectionName));
      added.push_back(file);
    }
    return added;
  }
  if (!mixed || read.joined.empty())
    return added;
  const std::string object =
      elfObject(target, DefinitionsSectionELF, 1 /*SHT_PROGBITS*/,
                0x80000000ULL /*SHF_EXCLUDE*/, mixedRecord());
  if (!object.empty())
    if (const char *file = temporaryFile(compilation, "o", object))
      added.push_back(file);
  return added;
}

/// The checks a link's inputs get before the linker runs, from one read of
/// each (RFC 0051 §5.2): a program that defines the allocator keeps it (the
/// loader binds `malloc` to the program's definition before the runtime's),
/// which is said once, naming the first input, an object or an archive,
/// that defines `malloc` strongly; and the records of the link's safe units
/// are compared. RFC 0057 §7.2: and what safe code uses that its unit does
/// not define is found among the inputs WeaveC compiled. False when two
/// units disagree or a use is foreign, and the link does not run.
static bool checkLinkInputs(clang::driver::Compilation &compilation,
                            clang::driver::Command &link,
                            const DriverOptions &weavec,
                            llvm::ArrayRef<const char *> commandLine,
                            const llvm::Triple &target) {
  if (!weavec.definitions)
    llvm::errs() << "weavec-cc: note: -fno-weavec-definitions: the safe units "
                    "of this link were not compared (RFC 0051)\n";
  std::vector<std::string> inputs;
  for (const clang::driver::InputInfo &input : link.getInputInfos())
    if (input.isFilename())
      inputs.emplace_back(input.getFilename());
  for (std::string &library :
       namedLibraries(commandLine, target, linksStatically(commandLine)))
    inputs.push_back(std::move(library));
  const llvm::opt::ArgStringList &old = link.getArguments();
  const auto has = [&old](llvm::StringRef flag) {
    return llvm::is_contained(old, flag);
  };
  const bool partial = has("-r");
  const LinkRead read =
      readLink(inputs,
               {.compare = weavec.definitions,
                .counts = weavec.summary.value_or(false),
                // (Mach-O's partial link carries the joined records; ELF's
                // reads them only to know that an input has one.)
                .join = partial,
                .partial = partial,
                .allocator = target.isOSDarwin() ? "_malloc" : "malloc"},
               llvm::errs());
  if (!read.allocator.empty())
    llvm::errs() << "weavec-cc: note: '" << read.allocator
                 << "' defines the allocator, which serves the program "
                    "instead of the WeaveC runtime's: the heap is "
                    "untracked, guards pass on it and releases are not "
                    "validated\n";
  const DefinitionsCompared &found = read.definitions;
  const ForeignChecked &foreign = read.foreign;
  if (found.safe != 0 && weavec.summary.value_or(false) &&
      found.mismatches == 0 && foreign.missing == 0) {
    const std::string output = link.getOutputFilenames().empty()
                                   ? std::string("a.out")
                                   : link.getOutputFilenames().front();
    llvm::errs() << "weavec: " << output << ": " << found.objects
                 << " objects, " << found.safe << " safe; ";
    if (weavec.definitions)
      llvm::errs() << found.types << " types, " << found.functions
                   << " functions and " << found.globals << " globals agree; ";
    // RFC 0057 §9: what leaves the code WeaveC compiled.
    llvm::errs() << foreign.contracts << " foreign function"
                 << (foreign.contracts == 1 ? "" : "s") << " by contract, "
                 << foreign.uncrossed << " with nothing crossing; ";
    if (foreign.unchecked == 0)
      llvm::errs() << "closed\n";
    else
      llvm::errs() << foreign.unchecked
                   << " called from code that is not safe with no contract\n";
  }
  if (found.mismatches != 0 || foreign.missing != 0)
    return false;
  // RFC 0057 §7.3: a shared library whose every object WeaveC compiled says
  // so, for the links that name it; and a partial link's object carries
  // its inputs' records.
  llvm::opt::ArgStringList more;
  if (partial)
    more = partialRecords(compilation, target, read);
  else if (foreign.whole && (has("-shared") || has("-dylib") || has("-bundle")))
    more = imageMark(compilation, target);
  if (!more.empty()) {
    llvm::opt::ArgStringList args(old.begin(), old.end());
    args.append(more.begin(), more.end());
    link.replaceArguments(args);
  }
  return true;
}

int runCc1(llvm::ArrayRef<const char *> argv, const char *argv0) {
  return runCc1Job(argv, argv0);
}

int runDriver(llvm::ArrayRef<const char *> commandLine, void *mainAddress) {
  // RFC 0059 §1.
  if (isCommandName(commandLine[0]))
    return runCommand(commandLine, mainAddress);
  // RFC 0038 amendment 24: response files (`@file`) expanded first, as
  // Clang's own driver does, so that what is read below (sources, assembly,
  // the sysroot) sees their arguments.
  llvm::BumpPtrAllocator responseStorage;
  llvm::SmallVector<const char *, 64> expanded(commandLine.begin(),
                                               commandLine.end());
  if (llvm::Error error = llvm::cl::ExpansionContext(
                              responseStorage, llvm::cl::TokenizeGNUCommandLine)
                              .expandResponseFiles(expanded)) {
    llvm::errs() << "weavec-cc: error: " << llvm::toString(std::move(error))
                 << '\n';
    return 1;
  }
  const llvm::ArrayRef<const char *> argv = expanded;
  // RFC 0033 §10: printed after everything Clang prints for `--version`.
  struct VersionTrailer {
    bool print = false;
    VersionTrailer() = default;
    VersionTrailer(const VersionTrailer &) = delete;
    VersionTrailer &operator=(const VersionTrailer &) = delete;
    ~VersionTrailer() {
      if (print)
        printVersion(llvm::outs());
    }
  } versionTrailer;
  if (argv.size() > 1) {
    const llvm::StringRef mode = argv[1];
    if (mode == "-cc1")
      return runCc1(argv.drop_front(2), argv[0]);
    if (mode == "--weavec-symbolize")
      return runSymbolizer(argv.drop_front(2));
    // RFC 0059 §1: the commands that were the compiler's options.
    if (llvm::StringRef command = mode; command.consume_front("--weavec-")) {
      if (command.starts_with("fix-bounds"))
        command = "fix --bounds";
      else
        command = command.split('=').first;
      llvm::errs() << "weavec-cc: error: no option '" << mode << "'";
      if (command == "audit" || command == "explain" || command == "check" ||
          command.starts_with("fix"))
        llvm::errs() << ": it is a command, 'weavec " << command << "'";
      llvm::errs() << '\n';
      return 1;
    }
    if (mode.starts_with("-cc1")) {
      llvm::errs() << "weavec-cc: error: '" << mode
                   << "' is Clang's tool, which weavec-cc does not include; "
                      "assembly sources are assembled by the system "
                      "assembler\n";
      return 1;
    }
  }

  const std::string executable =
      llvm::sys::fs::getMainExecutable(argv[0], mainAddress);
  // RFC 0049 §7: what each unit's ledger records, to run its rules again.
  driverCommand().arguments.assign(argv.begin(), argv.end());
  {
    llvm::SmallString<256> here;
    std::ignore = llvm::sys::fs::current_path(here);
    driverCommand().directory = here.str().str();
  }
  driverCommand().cxx = cxxDriverMode(argv);

  DriverOptions weavec;
  std::vector<const char *> clangArgs;
  // Storage for arguments synthesized here; a deque keeps the pointers
  // handed to `clangArgs` valid as it grows.
  std::deque<std::string> owned;
  bool printJobsOnly = false;
  bool hasSysroot = false;
  bool hasSource = false;
  bool onlyProbes = false;
  // RFC 0038 §6: an assembly source, or a compile that keeps its assembly,
  // goes through the system assembler (`-cc1as` is not in Clang's
  // libraries).
  bool assembles = false;
  clangArgs.push_back(argv[0]);
  // RFC 0039 §1: `weavec-c++` is Clang's `g++` mode, chosen here because the
  // executable Clang's driver sees is `weavec-cc` (a link's target).
  const bool cxxMode = cxxDriverMode(argv);
  if (cxxMode && llvm::none_of(argv, [](const char *arg) {
        return llvm::StringRef(arg).starts_with("--driver-mode=");
      }))
    clangArgs.push_back("--driver-mode=g++");
  for (const char *arg : argv.drop_front()) {
    std::string error;
    if (weavec.consume(arg, error)) {
      if (!error.empty()) {
        llvm::errs() << "weavec-cc: error: " << error << '\n';
        return 1;
      }
      continue;
    }
    const llvm::StringRef text(arg);
    if (text == "--help-weavec") {
      llvm::outs() << driverFlagsHelp();
      return 0;
    }
    // RFC 0033 §10: Clang's version block first, so a configure script that
    // reads the first line takes the Clang path; WeaveC's own after it.
    if (text == "--version")
      versionTrailer.print = true;
    if (text == "-###")
      printJobsOnly = true;
    if (text.starts_with("-isysroot") || text.starts_with("--sysroot"))
      hasSysroot = true;
    if (looksLikeAssembly(text) || text.starts_with("-save-temps") ||
        (llvm::StringRef(clangArgs.back()) == "-x" &&
         text.starts_with("assembler")) ||
        text.starts_with("-xassembler"))
      assembles = true;
    // A source file, or `-` (standard input) other than `-o`'s operand.
    if (looksLikeSource(text) ||
        (text == "-" && llvm::StringRef(clangArgs.back()) != "-o")) {
      onlyProbes = isProbe(text) && (onlyProbes || !hasSource);
      hasSource = true;
    }
    clangArgs.push_back(arg);
  }
  // (A rule's error, or a line of the summary, would be the probe's answer.)
  if (onlyProbes && weavec.safe) {
    weavec.safe = false;
    weavec.spellings.emplace_back("-fno-weavec-safe");
  }
  if (onlyProbes && weavec.summary.value_or(false)) {
    weavec.summary = false;
    weavec.spellings.emplace_back("-fno-weavec-summary");
  }
  if (weavec.enabled && weavec.safe && hasSource) {
    if (const std::string flag = assumingFlag(clangArgs, weavec);
        !flag.empty()) {
      llvm::errs() << "weavec-cc: error: '" << flag
                   << "' lets the optimizer assume what a safe unit does not "
                      "check (RFC 0051)\n";
      return 1;
    }
  }
  // Builds the runtime cannot serve are compiled without guards; the link
  // says so.
  std::string runtimeOff;
  if (weavec.enforces()) {
    runtimeOff = runtimeObstacle(clangArgs);
    if (!runtimeOff.empty()) {
      weavec.checks = DriverOptions::Checks::None;
      weavec.spellings.emplace_back("-fweavec-checks=none");
    }
  }
  // RFC 0048 §1 (D5): a safe unit compiled without optimization is checked
  // unless the command line chose its mode; every cc1 job is told.
  if (weavec.safe && !weavec.safeChecksGiven) {
    weavec.defaultSafeChecks(optimizes(clangArgs));
    weavec.safeChecksGiven = true;
    weavec.spellings.emplace_back(weavec.safeFull
                                      ? "-fweavec-safe-checks=full"
                                      : "-fweavec-safe-checks=bounds");
  }

  const auto add = [&](std::string arg) {
    owned.push_back(std::move(arg));
    clangArgs.push_back(owned.back().c_str());
  };
  if (assembles && llvm::none_of(clangArgs, [](const char *arg) {
        return llvm::StringRef(arg).ends_with("integrated-as");
      }))
    add("-fno-integrated-as");
  if (hasSource) {
    // Every cc1 job gets WeaveC's flags back, `-fno-weavec` included.
    for (const std::string &flag : weavec.spellings) {
      add("-Xclang");
      add(flag);
    }
    // (A file with annotations compiles as plain Clang too.)
    if (const std::string include =
            findResourceIncludeDir(argv[0], mainAddress);
        !include.empty()) {
      add("-isystem");
      add(include);
    }
    if (weavec.enabled) {
      add("-D__WEAVEC__=1");
      if (weavec.enforces()) {
        for (const std::string &macro : wantsLibraryChecks(
                 clangArgs, compilesCxx(clangArgs, cxxMode), weavec.fastSafe()))
          add("-D" + macro);
        for (const char *flag : reportFlags(clangArgs))
          add(flag);
      }
    }
  }
  if (!hasSysroot) {
    const std::string sysroot = getDefaultSysroot();
    if (!sysroot.empty()) {
      add("-isysroot");
      add(sysroot);
    }
  }

  // RFC 0034 §8: the driver's own diagnostics obey the -W options as
  // Clang's do (CMake's flag probes rely on
  // -Werror=unused-command-line-argument).
  const std::unique_ptr<clang::DiagnosticOptions> diagOptions =
      clang::CreateAndPopulateDiagOpts(clangArgs);
  auto *printer = new clang::TextDiagnosticPrinter(llvm::errs(), *diagOptions);
  printer->setPrefix("weavec-cc");
  clang::DiagnosticsEngine diags(
      llvm::makeIntrusiveRefCnt<clang::DiagnosticIDs>(), *diagOptions, printer);
  clang::ProcessWarningOptions(diags, *diagOptions,
                               *llvm::vfs::getRealFileSystem(),
                               /*ReportDiags=*/false);

  clang::driver::Driver driver(executable, llvm::sys::getDefaultTargetTriple(),
                               diags, "weavec-cc: WeaveC C and C++ compiler");
  driver.setTargetAndMode(
      clang::driver::ToolChain::getTargetAndModeFromProgramName(
          cxxMode ? "clang++" : "clang"));
  const auto cc1 = [](llvm::SmallVectorImpl<const char *> &args) {
    // A job of a tool Clang does not ship as a library (`-cc1as`).
    if (args.size() < 2 || llvm::StringRef(args[1]) != "-cc1") {
      llvm::errs() << "weavec-cc: error: '" << (args.size() < 2 ? "" : args[1])
                   << "' is Clang's tool, which weavec-cc does not include; "
                      "pass -fno-integrated-as\n";
      return 1;
    }
    return runCc1Job(llvm::ArrayRef(args).drop_front(2), args[0]);
  };
  driver.CC1Main = cc1;

  initializeTargets();
  const std::unique_ptr<clang::driver::Compilation> compilation(
      driver.BuildCompilation(clangArgs));
  if (!compilation || diags.hasErrorOccurred())
    return 1;
  if (weavec.enforces() && !weavec.ledger.empty() &&
      !isLedgerDirectory(weavec.ledger)) {
    if (const std::size_t count = countLedgers(*compilation); count > 1) {
      llvm::errs() << "weavec-cc: error: '-fweavec-ledger=" << weavec.ledger
                   << "' would receive " << count
                   << " ledgers; name a directory (ending in '/') to get one "
                      "ledger per unit\n";
      return 1;
    }
  }
  if (weavec.enforces() &&
      !addRuntimeLibraries(*compilation, argv[0], mainAddress, weavec,
                           linksStatically(clangArgs)))
    return 1;
  const bool links = llvm::any_of(
      compilation->getJobs(), [](const clang::driver::Command &job) {
        return job.getSource().getKind() == clang::driver::Action::LinkJobClass;
      });
  if (!runtimeOff.empty() && links)
    llvm::errs() << "weavec-cc: note: building without the WeaveC runtime ("
                 << runtimeOff << "): memory accesses are not guarded\n";
  replaceMissingLtoLibrary(*compilation);
  if (printJobsOnly) {
    compilation->getJobs().Print(llvm::errs(), "\n", /*Quote=*/true);
    return 0;
  }

  // Every cc1 job runs here, whatever their number, so that a WeaveC flag
  // means the same thing in a one-step build as in a `-c` build.
  for (clang::driver::Command &job : compilation->getJobs()) {
    if (!job.getArguments().empty() &&
        llvm::StringRef(job.getArguments().front()) == "-cc1")
      job.InProcess = true;
  }

  int status = 0;
  for (clang::driver::Command &job : compilation->getJobs()) {
    // After a failure the other inputs are still compiled, as Clang's driver
    // does (an agent's round sees every file's errors); nothing else runs.
    const bool compile = !job.getArguments().empty() &&
                         llvm::StringRef(job.getArguments().front()) == "-cc1";
    if (status != 0 && !compile)
      continue;
    // The objects exist now: their safe units' definitions can be compared,
    // and a program-defined allocator is visible.
    if (job.getSource().getKind() == clang::driver::Action::LinkJobClass &&
        weavec.enforces() &&
        !checkLinkInputs(*compilation, job, weavec, clangArgs,
                         compilation->getDefaultToolChain().getTriple())) {
      status = 1;
      continue;
    }
    const clang::driver::Command *failing = nullptr;
    const int rc = compilation->ExecuteCommand(job, failing);
    if (rc != 0) {
      status = rc < 0 ? 1 : rc;
      if (failing != nullptr) {
        const auto *action =
            llvm::dyn_cast<clang::driver::JobAction>(&failing->getSource());
        compilation->CleanupFileMap(compilation->getResultFiles(), action);
        compilation->CleanupFileMap(compilation->getFailureResultFiles(),
                                    action);
      }
    }
  }
  return status;
}

} // namespace weavec::frontend

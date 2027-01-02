# weavec::Frontend -- Clang FrontendAction / libTooling integration.
weavec_add_library(
  Frontend
  SOURCES Driver.cpp
          # RFC 0059: a compile's diagnostics as data, for weavec check.
          Collector.cpp
          Project.cpp
          Check.cpp
          Command.cpp
          New.cpp
          Explain.cpp
          ResourceDir.cpp
          # RFC 0035, RFC 0036: the guard passes, their frames, globals and
          # library calls, the unsafe regions and the enforcement ledger.
          EnforcementLedger.cpp
          GuardExpand.cpp
          GuardFrames.cpp
          GuardLoops.cpp
          GuardCompares.cpp
          GuardGlobals.cpp
          GuardInsert.cpp
          GuardLibrary.cpp
          GuardPass.cpp
          # RFC 0041: Safe C's rules and its bounds in the passes.
          GuardSafe.cpp
          GuardTyped.cpp
          # RFC 0058: marks at the stores of references.
          GuardRefs.cpp
          # RFC 0051: nothing undefined in safe functions.
          GuardDefine.cpp
          Definitions.cpp
          # RFC 0045: type-stable memory in fast safe units.
          GuardFast.cpp
          SafeBuiltins.cpp
          SafeCheck.cpp
          # RFC 0041 amendment 41: names that are no annotation.
          AnnotationNames.cpp
          # RFC 0051 §4: what a safe function may not assert.
          SafeHandlers.cpp
          SafeUndefined.cpp
          SafeVariadic.cpp
          # RFC 0057: contracts for code WeaveC did not compile.
          SafeForeign.cpp
          SafeGlobals.cpp
          SafeDrains.cpp
          SafeErased.cpp
          # RFC 0049: the fixes of the rules' errors, and weavec fix.
          SafeFix.cpp
          Fixer.cpp
          # RFC 0043: ownership's rules.
          SafeNames.cpp
          SafeOwnership.cpp
          SafeParts.cpp
          SafeElements.cpp
          SafeComplete.cpp
          SafeCursors.cpp
          SafeConditions.cpp
          SafeConst.cpp
          SafeChanges.cpp
          SafeChanges.h
          GuardChanges.cpp
          # RFC 0044: Safe C++.
          SafeCxx.cpp
          SafeCxxFlow.cpp
          # RFC 0054: one of several types.
          SafeCounts.cpp
          SafeDivided.cpp
          SafeEnds.cpp
          SafeIndexes.cpp
          SafeIterators.cpp
          SafeInherit.cpp
          SafePaths.cpp
          SafePositions.cpp
          SafeRefills.cpp
          SafeSpelling.cpp
          SafeSteps.cpp
          SafeCollected.cpp
          SafeApart.cpp
          SafeSwaps.cpp
          SafeHeld.cpp
          SafeInlined.cpp
          SafeHoles.cpp
          SafeLateClears.cpp
          SafeLateValues.cpp
          SafePairs.cpp
          SafePredicates.cpp
          SafeLooked.cpp
          SafeTags.cpp
          SafeThreads.cpp
          SafeTypes.cpp
          SafeValues.cpp
          SafeZeros.cpp
          GuardTypes.cpp
          GuardVectors.cpp
          # RFC 0040 §4.2: weavec symbolize.
          Symbolizer.cpp
          UnsafeRegions.cpp
  PUBLIC_DEPS weavec::Core
  USES_LLVM)

target_compile_definitions(
  weavecFrontend
  PRIVATE "WEAVEC_BUILD_RESOURCE_DIR=\"${WEAVEC_BUILD_RESOURCE_DIR}\""
          "WEAVEC_RESOURCE_DIR_RELATIVE=\"${WEAVEC_RESOURCE_DIR_RELATIVE}\""
          "WEAVEC_RUNTIME_ABI=${WEAVEC_RUNTIME_ABI}")

weavec_link_llvm(
  weavecFrontend
  Support
  Option
  Core
  Analysis
  # RFC 0032 §2.6: the symbols of a link's inputs (a program-defined
  # allocator).
  Object
  Passes
  # RFC 0040 §4.2: the symbolizer's line tables.
  Symbolize
  TransformUtils)
weavec_link_clang(
  weavecFrontend
  clangFrontend
  clangCodeGen
  # RFC 0043 §10: the CFG ownership's rules run on.
  clangAnalysis
  clangDriver
  clangParse
  clangSema
  clangSerialization
  clangAST
  clangBasic
  clangLex)

# Texts of the resources, embedded as the library table is in Core: each is
# `static constexpr char <name>Data[]` and `<name>Size` in <name>.inc.
function(weavec_embed_text NAME)
  set(_text "")
  foreach(_file IN LISTS ARGN)
    set(_path "${PROJECT_SOURCE_DIR}/resources/${_file}")
    set_property(
      DIRECTORY
      APPEND
      PROPERTY CMAKE_CONFIGURE_DEPENDS "${_path}")
    file(READ "${_path}" _hex HEX)
    # Several files: each after a line with its path, and a zero byte.
    list(LENGTH ARGN _count)
    if(_count GREATER 1)
      string(HEX "${_file}" _name)
      string(APPEND _text "${_name}0a${_hex}00")
    else()
      string(APPEND _text "${_hex}")
    endif()
  endforeach()
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "'\\\\x\\1'," _bytes "${_text}")
  file(
    CONFIGURE
    OUTPUT
    "${CMAKE_CURRENT_BINARY_DIR}/${NAME}.inc"
    CONTENT
    "// Generated from resources/ by lib/Frontend/CMakeLists.txt.
// NOLINTNEXTLINE(*-avoid-c-arrays)
static constexpr char @NAME@Data[] = {@_bytes@ '\\0'};
static constexpr std::size_t @NAME@Size = sizeof(@NAME@Data) - 1;
"
    @ONLY)
endfunction()

# RFC 0043 §12, RFC 0051 §10: the rules' explanations and the list of
# undefined behavior, for weavec explain.
weavec_embed_text(SafeRulesText safe/rules.md)
weavec_embed_text(SafeUndefinedText safe/undefined.md)
# The reports of a program that stopped, for the same command.
weavec_embed_text(ReportsText ../docs/pages/reference/reports.md)
# RFC 0059 §9: weavec agents, and the files weavec new writes.
weavec_embed_text(AgentsText safe/agents.md)
weavec_embed_text(
  NewProjectText
  new/instructions.md
  new/presets.json
  new/ignore
  new/c/CMakeLists.txt
  new/c/src/main.c
  new/c/src/words.c
  new/c/src/words.h
  new/c/test/words_test.c
  new/c++/CMakeLists.txt
  new/c++/src/main.cpp
  new/c++/src/words.cpp
  new/c++/src/words.h
  new/c++/test/words_test.cpp)
target_include_directories(weavecFrontend PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

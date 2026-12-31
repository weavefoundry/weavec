//===- LibrarySpecTest.cpp - The C library table of the guards ------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0036 §6: every row of LibrarySpec.txt is checked against an
// independent expectation table, written from the C standard, POSIX and the
// platform manuals in a notation of its own (`render` below), so that a
// wrong row fails. The other tests cover terms, parser errors, names,
// overloads and the fortified forms with their object-size argument.
//
//===----------------------------------------------------------------------===//

#include "weavec/Core/LibrarySpec.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace weavec::core {

//===----------------------------------------------------------------------===//
// The expectation notation
//===----------------------------------------------------------------------===//

static std::string renderParam(const LibraryParam &param) {
  using Access = LibraryParam::Access;
  std::string text;
  switch (param.type) {
  case LibraryParam::Type::Int:
    return "int";
  case LibraryParam::Type::Other:
    return "other";
  case LibraryParam::Type::Function:
    return "fn";
  case LibraryParam::Type::Pointer:
    break;
  }
  switch (param.access) {
  case Access::None:
    text = param.handle ? "handle" : "none";
    break;
  case Access::Read:
    text = "R";
    break;
  case Access::Write:
    text = "W";
    break;
  case Access::ReadWrite:
    text = "RW";
    break;
  }
  if (param.string)
    text += " str";
  if (param.scan)
    text += " scan=" + param.scan->str();
  if (param.bytes)
    text += " bytes=" + param.bytes->str();
  if (param.count)
    text += " count=" + param.count->str();
  if (param.null == LibraryParam::Null::Allowed && !param.handle)
    text += " nullable";
  if (param.null == LibraryParam::Null::AllowedIfZero)
    text += " nullable-if=" + (param.zeroTerm ? param.zeroTerm->str() : "?");
  if (param.effect == LibraryParam::Effect::Release)
    text += " releases";
  if (param.effect == LibraryParam::Effect::Realloc)
    text += " reallocs";
  if (param.owner)
    text += " owner" + param.ownerWith;
  if (!param.releasedBy.empty())
    text += "/" + param.releasedBy;
  if (param.kept)
    text += " kept";
  if (param.into)
    text += " into=a" + std::to_string(*param.into);
  return text;
}

static std::string renderParams(const LibraryEntry &entry) {
  std::string text;
  for (const LibraryParam &param : entry.params)
    text += (text.empty() ? "" : ", ") + renderParam(param);
  if (entry.variadic)
    text += text.empty() ? "..." : ", ...";
  return text;
}

static std::string renderResult(const LibraryEntry &entry) {
  switch (entry.result) {
  case LibraryEntry::Result::Void:
    return "void";
  case LibraryEntry::Result::Int:
    return entry.value ? "int value=" + entry.value->str() : "int";
  case LibraryEntry::Result::Pointer:
    if (entry.resultString)
      return entry.owned ? "ptr owned str" : "ptr str";
    if (entry.resultBytes)
      return "ptr bytes=" + entry.resultBytes->str();
    if (entry.resultOf)
      return std::string(entry.resultIsArgument ? "ptr is=a" : "ptr of=a") +
             std::to_string(*entry.resultOf) +
             (entry.ownedIfNull
                  ? " owned if a" + std::to_string(*entry.ownedIfNull) + "=null"
                  : "");
    if (entry.resultTable)
      return "ptr table=" + std::to_string(entry.resultTable->below) + "," +
             std::to_string(entry.resultTable->from);
    if (!entry.releasedBy.empty())
      return "ptr owned=" + entry.releasedBy +
             (entry.resultOver ? " over=a" + std::to_string(*entry.resultOver)
                               : "");
    return entry.owned ? "ptr owned" : "ptr";
  }
  return "?";
}

static std::string renderThread(const weavec::core::LibThread &thread) {
  static constexpr std::array<const char *, 9> Names{
      "locks", "trylocks", "unlocks", "waits", "makeslock",
      "joins", "detaches", "quits",   "once"};
  return std::string(Names.at(static_cast<std::size_t>(thread.does))) + "=" +
         std::to_string(thread.argument) + (thread.shared ? "/shared" : "") +
         (thread.result ? "/" + std::to_string(*thread.result) : "");
}

static std::string renderClauses(const LibraryEntry &entry) {
  std::vector<std::string> clauses;
  clauses.reserve(entry.disjoint.size());
  for (const LibDisjoint &d : entry.disjoint)
    clauses.push_back("disjoint=" + std::to_string(d.first) + "/" +
                      std::to_string(d.second) + "/" + d.length.str());
  if (entry.wide)
    clauses.emplace_back("wide");
  if (entry.format)
    clauses.push_back(std::string(entry.format->kind == LibFormat::Kind::Printf
                                      ? "printf="
                                      : "scanf=") +
                      std::to_string(entry.format->format) + "/" +
                      std::to_string(entry.format->first));
  if (entry.wrapper)
    clauses.push_back("wrapper=" + entry.wrapper->name +
                      (entry.wrapper->limit ? "/limit" : ""));
  if (entry.fills)
    clauses.push_back("fills=" + entry.fills->str());
  if (entry.permutes)
    clauses.push_back("permutes=" + entry.permutes->str());
  if (entry.copies)
    clauses.push_back("copies=a" + std::to_string(*entry.copies));
  if (entry.typed)
    clauses.push_back("typed=" + entry.typed->name + "/" +
                      std::to_string(entry.typedFlags));
  if (entry.exits)
    clauses.emplace_back("exits");
  if (entry.unwinds)
    clauses.emplace_back("unwinds");
  if (entry.spawns)
    clauses.push_back("spawns" +
                      (entry.spawn
                           ? "=" + std::to_string(entry.spawn->handle) + "/" +
                                 std::to_string(entry.spawn->function) + "/" +
                                 std::to_string(entry.spawn->argument)
                           : ""));
  if (entry.thread)
    clauses.push_back(renderThread(*entry.thread));
  if (entry.unshared)
    clauses.push_back("unshared" + (entry.unsharedForm.empty()
                                        ? std::string()
                                        : "=" + entry.unsharedForm));
  if (entry.alone)
    clauses.emplace_back("alone");
  if (!entry.requests.empty()) {
    std::string text = "requests=a" + std::to_string(entry.requestArgument);
    for (const LibraryEntry::Request &each : entry.requests)
      text += (each.writes ? " w" : " ") + std::to_string(each.number) + ":" +
              each.type;
    clauses.push_back(std::move(text));
  }
  if (entry.handler)
    clauses.emplace_back("handler");
  for (const LibraryChk &alias : entry.chk) {
    std::string text = "chk=" + alias.name + ":";
    for (std::size_t i = 0; i < alias.argumentOf.size(); ++i) {
      if (i != 0)
        text += '/';
      if (std::cmp_equal(i, alias.sizeArgument))
        text += "size";
      else if (alias.argumentOf[i] < 0)
        text += '_';
      else
        text += std::to_string(alias.argumentOf[i]);
    }
    clauses.push_back(text);
  }
  std::string text;
  for (const std::string &clause : clauses)
    text += (text.empty() ? "" : " ") + clause;
  return text;
}

namespace {
/// One row of the expectation table.
struct Expectation {
  /// The function; `name#2` for its second overload in file order.
  std::string_view name;
  std::string_view params;
  std::string_view result;
  std::string_view clauses;
};
} // namespace

//===----------------------------------------------------------------------===//
// Helpers
//===----------------------------------------------------------------------===//

static std::string parseError(std::string_view text) {
  std::string error;
  const auto spec = LibrarySpec::parse(text, error);
  EXPECT_FALSE(spec.has_value()) << text;
  return error;
}

static LibrarySpec parseOk(std::string_view text) {
  std::string error;
  auto spec = LibrarySpec::parse(text, error);
  EXPECT_TRUE(spec.has_value()) << error;
  return spec ? std::move(*spec) : LibrarySpec{};
}

//===----------------------------------------------------------------------===//
// The shipped table and the syntax
//===----------------------------------------------------------------------===//

TEST(LibrarySpecTest, ShippedTableParses) {
  std::string error;
  EXPECT_TRUE(LibrarySpec::parse(LibrarySpec::shippedText(), error)) << error;
  EXPECT_TRUE(LibrarySpec::shippedText().starts_with("# LibrarySpec.txt"));
  EXPECT_GE(LibrarySpec::shipped().entries().size(), 600U);
}

TEST(LibrarySpecTest, ContinuationsAndComments) {
  const LibrarySpec spec = parseOk("# a comment\n"
                                   "f (r:str, \\\n"
                                   "   int) -> int;   # trailing comment\n"
                                   "\n"
                                   "g (w:bytes(a1), int) -> void;\n");
  ASSERT_EQ(spec.entries().size(), 2U);
  EXPECT_EQ(spec.entries()[0].name, "f");
  EXPECT_EQ(spec.entries()[0].params.size(), 2U);
  EXPECT_EQ(spec.entries()[0].line, 2U);
  EXPECT_EQ(spec.entries()[1].line, 5U);
}

TEST(LibrarySpecTest, TermsParsePrintAndEvaluate) {
  const auto roundTrip = [](std::string_view text) {
    std::string error;
    const auto term = LibTerm::parse(text, error);
    EXPECT_TRUE(term.has_value()) << text << ": " << error;
    return term ? term->str() : error;
  };
  EXPECT_EQ(roundTrip("a0*a1+1"), "a0*a1+1");
  EXPECT_EQ(roundTrip("a0 + a1 * a2"), "a0+a1*a2");
  EXPECT_EQ(roundTrip("(a0+a1)*a2"), "(a0+a1)*a2");
  EXPECT_EQ(roundTrip("min(a2, strlen(a1)+1)"), "min(a2,strlen(a1)+1)");
  EXPECT_EQ(roundTrip("a3-1"), "a3-1");
  EXPECT_EQ(roundTrip("(a0+7)/8"), "(a0+7)/8");
  EXPECT_EQ(roundTrip("a0*4/3"), "a0*4/3");
  EXPECT_EQ(roundTrip("a1 - a0"), "a1-a0");
  EXPECT_EQ(roundTrip("(a1-a0)/4"), "(a1-a0)/4");
  EXPECT_EQ(roundTrip("a1-a0-1"), "a1-a0-1");
  std::string error;
  const auto sum = LibTerm::parse("a0+a1*a2", error);
  ASSERT_TRUE(sum.has_value());
  EXPECT_EQ(sum->kind, LibTerm::Kind::Sum);
  EXPECT_EQ(sum->operands[1].kind, LibTerm::Kind::Product);
  for (const char *bad :
       {"", "a", "a0+", "min(a0)", "a0 a1", "a256", "strlen(x)", "fmtlen(a1)",
        "BUFSIZ", "a1-b", "x0", "a0/0", "a0/a1", "a0/-2", "4-a0", "a0*2-a1",
        "a1-a256"})
    EXPECT_FALSE(LibTerm::parse(bad, error).has_value()) << bad;

  const LibTerm::Values values{
      .argument = [](unsigned i) -> std::optional<std::int64_t> {
        return i < 3 ? std::optional<std::int64_t>(10 * (i + 1)) : std::nullopt;
      },
      .stringLength = [](unsigned) -> std::optional<std::int64_t> {
        return 5;
      }};
  const auto eval = [&](std::string_view text) {
    std::string why;
    return LibTerm::parse(text, why)->evaluate(values);
  };
  EXPECT_EQ(eval("a0*a1+1"), 201);
  EXPECT_EQ(eval("min(a2,strlen(a1)+1)"), 6);
  EXPECT_EQ(eval("a2-31"), -1);
  EXPECT_EQ(eval("(a0+7)/8"), 2);
  EXPECT_EQ(eval("(a0-17)/8"), -1);
  EXPECT_EQ(eval("a3"), std::nullopt);
  // Two addresses: only the running program has them.
  EXPECT_EQ(eval("a1-a0"), std::nullopt);
  EXPECT_EQ(eval("9223372036854775807+a0"), std::nullopt);
  EXPECT_EQ(eval("4611686018427387904*a1"), std::nullopt);
}

TEST(LibrarySpecTest, ParserErrorsNameTheLineAndTheProblem) {
  struct Case {
    const char *text;
    const char *error;
  };
  const std::vector<Case> cases = {
      {"f (int -> int;", "LibrarySpec.txt:1: 'f': expected ')' after the "
                         "parameters"},
      {"f (int, \\\n   bogus) -> int;",
       "LibrarySpec.txt:2: 'f': expected a parameter, found 'bogus'"},
      {"f (r:bytez(a0)) -> int;", "unknown parameter flag 'bytez'"},
      {"f (r:null-ok:null-if-zero(a1), int) -> int;",
       "'null-ok' and 'null-if-zero' exclude each other"},
      {"f (w:bytes(a3), int) -> int;",
       "argument a3 of parameter 0 is past the row's parameters"},
      {"f (w:bytes(a1):count(a1), int) -> int wide;",
       "'bytes' and 'count' exclude each other"},
      {"f (w:count(a1), int) -> int;", "'count' needs a wide row"},
      {"f (w:str) -> int;", "'str' needs 'r' or 'rw'"},
      {"f () -> ptr:table(256);", "after the bytes before the table's zero"},
      {"f () -> ptr:table(256, 65537);",
       "the bytes from the table's zero on out of range"},
      {"f (r:str:str) -> int;", "duplicate flag 'str'"},
      {"f (w:scan) -> ptr;", "'scan' needs 'r'"},
      {"f (r:scan(a3)) -> ptr;",
       "argument a3 of parameter 0 is past the row's parameters"},
      {"f (r:scan) -> void;", "'scan' needs a result"},
      {"f (r:scan) -> ptr wrapper(f);", "'scan' excludes 'wrapper'"},
      {"f (int) -> fresh(free);", "expected 'void', 'int' or 'ptr'"},
      {"f (r) -> int:extent(1);", "expected 'value(…)' after 'int:'"},
      {"f (r) -> int:value(a3);",
       "argument a3 of the result is past the row's parameters"},
      {"f (w:bytes(a1), int) -> void wrapper(f,room);",
       "expected 'limit' after the wrapper name's ','"},
      {"f (w:bytes(a1), int) -> void wrapper(f,limit,limit);",
       "after the wrapper name"},
      {"f (int, int) -> void fills(0);", "'fills' needs a written argument"},
      {"f (r:bytes(a1), int) -> void copies(a0);",
       "'copies' needs a written argument"},
      {"f (w:bytes(a1), int) -> void copies(a1);",
       "'copies(a1)' names no pointer the call reads through"},
      {"f (w:bytes(a1), int, r) -> void copies(a2) copies(a2);",
       "duplicate clause 'copies'"},
      {"f (r:bytes(a1), int) -> void permutes(a1);",
       "'permutes' needs a written argument"},
      {"f (w:bytes(a1), int) -> void fills(a3);",
       "argument a3 of 'fills' is past the row's parameters"},
      {"f (w:bytes(a1), int) -> void fills(0) fills(0);",
       "duplicate clause 'fills'"},
      {"f (r:str) -> int wrapper(g);", "'wrapper(g)' must name the row"},
      {"f (r:str) -> int wrapper(f_at);", "'wrapper(f_at)' must name the row"},
      {"f (w:bytes(a1), int) -> void wrapper(f) wrapper(f);",
       "duplicate clause 'wrapper'"},
      {"f () -> int", "expected ';' at the end of the entry"},
      {"f () -> int; g () -> int;", "unexpected text after ';'"},
      {"f (r, int) -> int chk(__f_chk:0,5);",
       "alias '__f_chk' names an argument past the row's parameters"},
      {"f (r, int) -> int chk(__f_chk:0,1,size,size);",
       "an alias has at most one 'size' argument"},
      {"f (int) -> int chk(g:0);\ng (int) -> int;",
       "alias 'g' is already a row or an alias"},
      {"f (r:str, ...) -> int printf(0,1) scanf(0,1);",
       "a row has at most one format clause"},
      {"f (w, r) -> int disjoint(0,5,1);",
       "'disjoint' names an argument past the row's parameters"},
      {"f () -> int frobnicate;", "unknown clause 'frobnicate'"},
  };
  for (const Case &c : cases) {
    const std::string error = parseError(c.text);
    EXPECT_NE(error.find(c.error), std::string::npos)
        << c.text << "\n  gave: " << error;
  }
}

//===----------------------------------------------------------------------===//
// Names, aliases and fortified forms
//===----------------------------------------------------------------------===//

/// The row arguments that call arguments 0..count-1 become ('size' -2).
static std::vector<int> remap(std::string_view callee, unsigned count) {
  const auto match = LibrarySpec::shipped().lookup(callee);
  EXPECT_TRUE(match.has_value()) << callee;
  std::vector<int> rows;
  for (unsigned i = 0; match && i < count; ++i)
    rows.push_back(
        std::cmp_equal(i, match->sizeArgument()) ? -2 : match->rowArgument(i));
  return rows;
}

static std::string resolvedName(std::string_view callee) {
  const auto match = LibrarySpec::shipped().lookup(callee);
  return match ? match->entry->name : "<none>";
}

TEST(LibrarySpecTest, NamesResolveDirectlyAndBehindBuiltinPrefix) {
  const LibrarySpec &spec = LibrarySpec::shipped();
  EXPECT_EQ(resolvedName("memcpy"), "memcpy");
  EXPECT_EQ(resolvedName("__builtin_memcpy"), "memcpy");
  EXPECT_EQ(resolvedName("__builtin_strlen"), "strlen");
  EXPECT_EQ(resolvedName("json_decref"), "<none>");
  EXPECT_EQ(resolvedName("__builtin_json_decref"), "<none>");
  EXPECT_EQ(spec.find("__builtin_memcpy"), nullptr);
  const auto plain = spec.lookup("__builtin_memcpy");
  ASSERT_TRUE(plain.has_value());
  EXPECT_EQ(plain->alias, nullptr);
  EXPECT_EQ(plain->sizeArgument(), -1);
  EXPECT_EQ(plain->rowArgument(2), 2);
  EXPECT_EQ(plain->callArgument(1), 1);
}

TEST(LibrarySpecTest, MacOSFortifiedSpellingsCarryTheObjectSize) {
  // secure/_string.h: __builtin___X_chk(dst, ..., __darwin_obsz(dst)).
  EXPECT_EQ(remap("__builtin___memcpy_chk", 4),
            (std::vector<int>{0, 1, 2, -2}));
  EXPECT_EQ(remap("__builtin___memset_chk", 4),
            (std::vector<int>{0, 1, 2, -2}));
  EXPECT_EQ(remap("__builtin___strcpy_chk", 3), (std::vector<int>{0, 1, -2}));
  EXPECT_EQ(remap("__builtin___stpcpy_chk", 3), (std::vector<int>{0, 1, -2}));
  EXPECT_EQ(remap("__builtin___strcat_chk", 3), (std::vector<int>{0, 1, -2}));
  EXPECT_EQ(remap("__builtin___strncpy_chk", 4),
            (std::vector<int>{0, 1, 2, -2}));
  EXPECT_EQ(remap("__builtin___strlcpy_chk", 4),
            (std::vector<int>{0, 1, 2, -2}));
  EXPECT_EQ(remap("__builtin___memccpy_chk", 5),
            (std::vector<int>{0, 1, 2, 3, -2}));
  // secure/_stdio.h: the flag and the object size precede the format.
  EXPECT_EQ(remap("__builtin___sprintf_chk", 6),
            (std::vector<int>{0, -1, -2, 1, 2, 3}));
  EXPECT_EQ(remap("__builtin___snprintf_chk", 7),
            (std::vector<int>{0, 1, -1, -2, 2, 3, 4}));
  EXPECT_EQ(remap("__builtin___vsprintf_chk", 5),
            (std::vector<int>{0, -1, -2, 1, 2}));
  EXPECT_EQ(remap("__builtin___vsnprintf_chk", 6),
            (std::vector<int>{0, 1, -1, -2, 2, 3}));
  EXPECT_EQ(resolvedName("__builtin___sprintf_chk"), "sprintf");
  EXPECT_EQ(remap("__snprintf_chk", 6), (std::vector<int>{0, 1, -1, -2, 2, 3}));
  const auto sprintfChk =
      LibrarySpec::shipped().lookup("__builtin___sprintf_chk");
  ASSERT_TRUE(sprintfChk.has_value());
  EXPECT_EQ(sprintfChk->callArgument(1), 3);
  EXPECT_EQ(sprintfChk->callArgument(2), 4);
  EXPECT_EQ(sprintfChk->sizeArgument(), 2);
}

TEST(LibrarySpecTest, GlibcFortifiedSpellingsCarryTheObjectSize) {
  EXPECT_EQ(remap("__memcpy_chk", 4), (std::vector<int>{0, 1, 2, -2}));
  EXPECT_EQ(remap("__strcpy_chk", 3), (std::vector<int>{0, 1, -2}));
  EXPECT_EQ(remap("__explicit_bzero_chk", 3), (std::vector<int>{0, 1, -2}));
  // bits/stdio2.h: a flag, not a size, precedes the format.
  EXPECT_EQ(remap("__printf_chk", 3), (std::vector<int>{-1, 0, 1}));
  EXPECT_EQ(remap("__fprintf_chk", 4), (std::vector<int>{0, -1, 1, 2}));
  EXPECT_EQ(remap("__asprintf_chk", 4), (std::vector<int>{0, -1, 1, 2}));
  EXPECT_EQ(remap("__syslog_chk", 4), (std::vector<int>{0, -1, 1, 2}));
  EXPECT_EQ(remap("__fgets_chk", 4), (std::vector<int>{0, -2, 1, 2}));
  EXPECT_EQ(remap("__fread_chk", 5), (std::vector<int>{0, -2, 1, 2, 3}));
  EXPECT_EQ(remap("__read_chk", 4), (std::vector<int>{0, 1, 2, -2}));
  EXPECT_EQ(remap("__pread64_chk", 5), (std::vector<int>{0, 1, 2, 3, -2}));
  EXPECT_EQ(remap("__getcwd_chk", 3), (std::vector<int>{0, 1, -2}));
  EXPECT_EQ(remap("__recv_chk", 5), (std::vector<int>{0, 1, 2, -2, 3}));
  EXPECT_EQ(remap("__wmemcpy_chk", 4), (std::vector<int>{0, 1, 2, -2}));
  // __mbstowcs_chk's size counts wide characters the row's bytes do not.
  EXPECT_EQ(remap("__mbstowcs_chk", 4), (std::vector<int>{0, 1, 2, -1}));
  EXPECT_EQ(remap("__open_2", 2), (std::vector<int>{0, 1}));
  // Renames rather than fortified forms.
  EXPECT_EQ(resolvedName("__isoc99_sscanf"), "sscanf");
  EXPECT_EQ(resolvedName("__isoc23_strtol"), "strtol");
  EXPECT_EQ(resolvedName("__xpg_basename"), "basename");
  EXPECT_EQ(remap("__isoc99_fscanf", 4), (std::vector<int>{0, 1, 2, 3}));
}

// RFC 0043 amendment 54: what an owned result says releases its block is a row
// that releases its first argument.
TEST(LibrarySpecTest, OwnedResultsNameTheirRelease) {
  const LibrarySpec &table = LibrarySpec::shipped();
  for (const LibraryEntry &entry : table.entries()) {
    if (entry.releaser().empty())
      continue;
    const LibraryEntry *releases = nullptr;
    for (const LibraryEntry &each : table.entries())
      if (each.name == entry.releaser())
        releases = &each;
    ASSERT_NE(releases, nullptr) << entry.name;
    ASSERT_FALSE(releases->params.empty()) << entry.name;
    EXPECT_EQ(releases->params.front().effect, LibraryParam::Effect::Release)
        << entry.name;
  }
  std::string error;
  EXPECT_FALSE(
      LibrarySpec::parse("f (int) -> ptr:owned(1);\n", error).has_value());
  EXPECT_NE(error.find("the function that releases"), std::string::npos)
      << error;
  EXPECT_FALSE(
      LibrarySpec::parse("f (w:owner(> 0)) -> int;\n", error).has_value());
  EXPECT_FALSE(
      LibrarySpec::parse("f (w:owner(== 0, )) -> int;\n", error).has_value());
  EXPECT_FALSE(LibrarySpec::parse("f (w) -> ptr:owned-if-null(0);\n", error)
                   .has_value());
}

TEST(LibrarySpecTest, RequestsNameTypes) {
  std::string error;
  const std::optional<LibrarySpec> parsed = LibrarySpec::parse(
      "f (int, int, ...) -> int requests(a1, w 0x1F: size, 7: int);\n", error);
  ASSERT_TRUE(parsed.has_value()) << error;
  EXPECT_EQ(renderClauses(parsed->entries()[0]), "requests=a1 w31:size 7:int");
  for (const char *row : {"f (int, int) -> int requests(a1, 7: int);\n",
                          "f (int, int, ...) -> int requests(a2, 7: int);\n",
                          "f (int, int, ...) -> int requests(a1);\n",
                          "f (int, int, ...) -> int requests(a1, 7);\n",
                          "f (int, int, ...) -> int requests(a1, 0x: int);\n",
                          "f (int, int, ...) -> int requests(a1, w: int);\n",
                          "f (int, int, ...) -> int requests(a1, 7: 3);\n"})
    EXPECT_FALSE(LibrarySpec::parse(row, error).has_value()) << row;
}

// RFC 0044 section 2: the classes that erase the type of what they hold.
TEST(LibrarySpecTest, ClassRowsNameErasedTypes) {
  const LibrarySpec &table = LibrarySpec::shipped();
  for (const char *name : {"std::function", "std::move_only_function",
                           "std::any", "std::packaged_task", "std::thread",
                           "std::jthread", "std::future", "std::shared_future"})
    EXPECT_TRUE(table.classIs(name, "erased")) << name;
  EXPECT_FALSE(table.classIs("std::vector", "erased"));
  std::string error;
  const auto parsed = LibrarySpec::parse("class a::b : erased;\n", error);
  ASSERT_TRUE(parsed.has_value()) << error;
  EXPECT_TRUE(parsed->classIs("a::b", "erased"));
  EXPECT_TRUE(parsed->entries().empty());
  EXPECT_FALSE(LibrarySpec::parse("class a : owned;\n", error).has_value());
  EXPECT_NE(error.find("expected 'erased'"), std::string::npos) << error;
  // RFC 0044 section 5: member functions that reset their object.
  EXPECT_TRUE(table.classMember("std::vector", "resets", "clear"));
  EXPECT_TRUE(table.classMember("std::basic_string", "resets", "assign"));
  EXPECT_TRUE(table.classMember("std::unique_ptr", "resets", "reset"));
  EXPECT_TRUE(table.classMember("std::any", "resets", "reset"));
  EXPECT_FALSE(table.classMember("std::vector", "resets", "pop_back"));
  EXPECT_FALSE(table.classMember("std::map", "resets", "assign"));
  // RFC 0044 section 8: shared pointers.
  EXPECT_TRUE(table.classIs("std::shared_ptr", "shared"));
  EXPECT_FALSE(table.classIs("std::unique_ptr", "shared"));
  EXPECT_FALSE(table.classIs("std::expected", "shared"));
  const auto both =
      LibrarySpec::parse("class a : erased, shared, resets(f, g);\n", error);
  ASSERT_TRUE(both.has_value()) << error;
  EXPECT_TRUE(both->classIs("a", "shared"));
  EXPECT_TRUE(both->classIs("a", "erased"));
  EXPECT_TRUE(both->classMember("a", "resets", "g"));
  EXPECT_FALSE(both->classMember("a", "resets", "h"));
}

// RFC 0050 section 2: the views whose element access the library checks.
TEST(LibrarySpecTest, ClassRowsNameCheckedViews) {
  const LibrarySpec &table = LibrarySpec::shipped();
  EXPECT_TRUE(table.classIs("std::basic_string_view", "checked"));
  EXPECT_TRUE(table.classIs("std::span", "checked"));
  EXPECT_FALSE(table.classIs("std::vector", "checked"));
  EXPECT_FALSE(table.classIs("std::reverse_iterator", "checked"));
  std::string error;
  const auto parsed = LibrarySpec::parse("class a::v : checked;\n", error);
  ASSERT_TRUE(parsed.has_value()) << error;
  EXPECT_TRUE(parsed->classIs("a::v", "checked"));
}

// RFC 0050, amendment 13: the classes that take characters as strings.
TEST(LibrarySpecTest, ClassRowsNameTexts) {
  const LibrarySpec &table = LibrarySpec::shipped();
  for (const char *name :
       {"std::basic_string", "std::basic_string_view", "std::basic_ostream"})
    EXPECT_TRUE(table.classIs(name, "texts")) << name;
  EXPECT_FALSE(table.classIs("std::span", "texts"));
  EXPECT_FALSE(table.classIs("std::unique_ptr", "texts"));
}

// RFC 0050, amendment 15: a format compared with its arguments.
TEST(LibrarySpecTest, ClassRowsNameFormats) {
  const LibrarySpec &table = LibrarySpec::shipped();
  EXPECT_TRUE(table.classIs("std::basic_format_string", "formats"));
  EXPECT_FALSE(table.classIs("std::basic_string_view", "formats"));
  EXPECT_TRUE(table.classIs("std::basic_format_context", "context"));
  EXPECT_TRUE(table.classIs("std::basic_format_parse_context", "context"));
  EXPECT_TRUE(table.classIs("std::__format::__output_buffer", "context"));
}

// RFC 0047 section 1: members that take or return a pointer with a count.
TEST(LibrarySpecTest, ClassRowsBoundPointers) {
  const LibrarySpec &table = LibrarySpec::shipped();
  for (const char *name : {"std::basic_string", "std::basic_string_view",
                           "std::span", "std::vector", "std::array"})
    EXPECT_EQ(table.countOf(name, "data"), std::optional<std::string>("size"))
        << name;
  EXPECT_FALSE(table.countOf("std::vector", "begin").has_value());
  EXPECT_FALSE(table.countOf("std::list", "data").has_value());
  EXPECT_TRUE(table.classMember("std::basic_string", "strings", "c_str"));
  EXPECT_FALSE(table.classMember("std::basic_string", "strings", "data"));
  const auto bounds = [&](const char *name, const char *member) {
    std::vector<std::tuple<unsigned, unsigned, bool>> found;
    for (const ArgumentBound &bound : table.argumentBounds(name, member))
      found.emplace_back(bound.pointer, bound.count, bound.ended);
    std::ranges::sort(found);
    return found;
  };
  using Bounds = std::vector<std::tuple<unsigned, unsigned, bool>>;
  EXPECT_EQ(bounds("std::span", "span"), (Bounds{{0, 1, false}, {0, 1, true}}));
  EXPECT_EQ(bounds("std::basic_string_view", "basic_string_view"),
            (Bounds{{0, 1, false}, {0, 1, true}}));
  EXPECT_EQ(bounds("std::basic_string", "basic_string"),
            (Bounds{{0, 1, false}, {0, 1, true}}));
  for (const char *member : {"append", "assign"})
    EXPECT_EQ(bounds("std::basic_string", member),
              (Bounds{{0, 1, false}, {0, 1, true}}))
        << member;
  EXPECT_EQ(bounds("std::basic_string", "insert"), (Bounds{{1, 2, false}}));
  EXPECT_EQ(bounds("std::basic_string", "replace"), (Bounds{{2, 3, false}}));
  EXPECT_EQ(bounds("std::basic_string", "compare"), (Bounds{{2, 3, false}}));
  for (const char *member : {"find", "rfind"}) {
    EXPECT_EQ(bounds("std::basic_string", member), (Bounds{{0, 2, false}}))
        << member;
    EXPECT_EQ(bounds("std::basic_string_view", member), (Bounds{{0, 2, false}}))
        << member;
  }
  EXPECT_EQ(bounds("std::basic_string_view", "compare"),
            (Bounds{{2, 3, false}}));
  EXPECT_EQ(bounds("std::vector", "vector"), (Bounds{{0, 1, true}}));
  EXPECT_EQ(bounds("std::vector", "assign"), (Bounds{{0, 1, true}}));
  EXPECT_EQ(bounds("std::vector", "insert"), (Bounds{{1, 2, true}}));
  EXPECT_EQ(bounds("std::basic_ostream", "write"), (Bounds{{0, 1, false}}));
  for (const char *member : {"read", "get", "getline"})
    EXPECT_EQ(bounds("std::basic_istream", member), (Bounds{{0, 1, false}}))
        << member;
  EXPECT_TRUE(bounds("std::vector", "push_back").empty());
  std::string error;
  const auto parsed = LibrarySpec::parse(
      "class a : counts(p, n), counted(f, 1, 2), ended(a, 0, 1), "
      "strings(s);\n",
      error);
  ASSERT_TRUE(parsed.has_value()) << error;
  EXPECT_EQ(parsed->countOf("a", "p"), std::optional<std::string>("n"));
  EXPECT_TRUE(parsed->classMember("a", "strings", "s"));
  ASSERT_EQ(parsed->argumentBounds("a", "f").size(), 1U);
  EXPECT_EQ(parsed->argumentBounds("a", "f")[0].count, 2U);
  ASSERT_EQ(parsed->argumentBounds("a", "a").size(), 1U);
  EXPECT_TRUE(parsed->argumentBounds("a", "a")[0].ended);
  EXPECT_FALSE(LibrarySpec::parse("class a : counts(p);\n", error));
  EXPECT_FALSE(LibrarySpec::parse("class a : counted(f, 1);\n", error));
}

// RFC 0046 section 1: threads, locks, guards and what threads may share.
TEST(LibrarySpecTest, ClassRowsNameThreadsAndLocks) {
  const LibrarySpec &table = LibrarySpec::shipped();
  for (const char *name : {"std::thread", "std::jthread"}) {
    EXPECT_TRUE(table.classIs(name, "thread")) << name;
    EXPECT_TRUE(table.classMember(name, "joins", "join")) << name;
    EXPECT_TRUE(table.classMember(name, "detaches", "detach")) << name;
  }
  EXPECT_FALSE(table.classIs("std::future", "thread"));
  EXPECT_TRUE(table.functionIs("std::async", "spawns"));
  for (const char *name : {"_exit",        "_Exit",         "abort",
                           "alarm",        "clock_gettime", "close",
                           "dup",          "dup2",          "fsync",
                           "ftruncate",    "getpid",        "getppid",
                           "getpgrp",      "kill",          "lseek",
                           "pause",        "pipe",          "poll",
                           "pthread_kill", "pthread_self",  "pthread_sigmask",
                           "raise",        "read",          "recv",
                           "sem_post",     "send",          "sigaction",
                           "sigaddset",    "sigdelset",     "sigemptyset",
                           "sigfillset",   "sigismember",   "signal",
                           "sigprocmask",  "sleep",         "strlen",
                           "tcflush",      "tcgetattr",     "tcsetattr",
                           "time",         "unlink",        "wait",
                           "waitpid",      "write",         "__errno_location",
                           "__error"})
    EXPECT_TRUE(table.functionIs(name, "signal-safe")) << name;
  EXPECT_FALSE(table.functionIs("exit", "signal-safe"));
  EXPECT_FALSE(table.functionIs("malloc", "signal-safe"));
  EXPECT_FALSE(table.functionIs("std::invoke", "spawns"));
  EXPECT_TRUE(table.functionIs("std::make_shared", "fresh"));
  EXPECT_FALSE(table.functionIs("std::get", "fresh"));
  for (const char *name :
       {"std::basic_ios::rdbuf", "std::basic_ios::tie", "std::basic_ios::init",
        "std::basic_ostream::basic_ostream",
        "std::basic_istream::basic_istream",
        "std::basic_iostream::basic_iostream",
        "std::basic_osyncstream::basic_osyncstream",
        "std::basic_syncbuf::basic_syncbuf", "std::basic_streambuf::pubsetbuf",
        "std::locale::locale", "std::pmr::set_default_resource"})
    EXPECT_TRUE(table.functionIs(name, "keeps")) << name;
  // What a standard library template makes and does not change (RFC 0053,
  // amendments 24 to 26).
  EXPECT_TRUE(table.functionIs("std::make_pair", "makes"));
  EXPECT_TRUE(table.functionIs("std::make_shared", "makes"));
  EXPECT_FALSE(table.functionIs("std::visit", "makes"));
  EXPECT_TRUE(table.functionIs("std::ranges::find", "reads"));
  EXPECT_TRUE(table.functionIs("std::format", "reads"));
  EXPECT_FALSE(table.functionIs("std::ranges::sort", "reads"));
  EXPECT_TRUE(table.functionIs("std::begin", "reaches"));
  EXPECT_TRUE(table.functionIs("std::ranges::next", "reaches"));
  EXPECT_FALSE(table.functionIs("std::find", "reaches"));
  EXPECT_TRUE(table.functionIs("std::swap", "swaps"));
  EXPECT_FALSE(table.functionIs("std::swap", "reads"));
  for (const char *name :
       {"std::remove", "std::ranges::remove", "std::remove_copy", "std::erase"})
    EXPECT_TRUE(table.functionIs(name, "compares")) << name;
  EXPECT_FALSE(table.functionIs("std::replace", "compares"));
  EXPECT_TRUE(table.functionIs("std::locale::locale", "adopts"));
  EXPECT_TRUE(table.functionIs("std::invoke", "invokes"));
  EXPECT_FALSE(table.functionIs("std::apply", "invokes"));
  for (const char *name :
       {"std::invoke", "std::invoke_r", "std::visit", "std::apply"})
    EXPECT_TRUE(table.functionIs(name, "answers")) << name;
  EXPECT_FALSE(table.functionIs("std::accumulate", "answers"));
  EXPECT_TRUE(table.classIs("std::back_insert_iterator", "inserts"));
  EXPECT_FALSE(table.classIs("std::vector", "inserts"));
  EXPECT_TRUE(
      table.classIs("std::ranges::__detail::_CachedPosition", "caches"));
  EXPECT_TRUE(table.classIs("std::ranges::__non_propagating_cache", "caches"));
  EXPECT_TRUE(table.classIs("std::coroutine_handle", "coroutine"));
  EXPECT_TRUE(table.classIs("weavec::channel", "unsynchronized"));
  EXPECT_TRUE(table.classIs("weavec::event", "unsynchronized"));
  EXPECT_TRUE(table.classIs("weavec::semaphore", "unsynchronized"));
  EXPECT_TRUE(table.classMember("weavec::scope", "finishes", "join"));
  EXPECT_FALSE(table.classMember("weavec::scope", "finishes", "join_for"));
  EXPECT_TRUE(table.classIs("std::_Bind", "decays"));
  EXPECT_TRUE(table.classIs("std::_Bind_result", "decays"));
  EXPECT_TRUE(table.classIs("std::__bind", "decays"));
  EXPECT_TRUE(table.classIs("std::__bind_r", "decays"));
  EXPECT_TRUE(table.classIs("std::allocator", "heap"));
  EXPECT_FALSE(table.classIs("std::pmr::polymorphic_allocator", "heap"));
  // RFC 0074 §1: what the functions of a container return of its elements.
  for (const std::string container :
       {"std::vector", "std::deque", "std::list", "std::map", "std::multimap",
        "std::set", "std::multiset", "std::unordered_map",
        "std::unordered_multimap", "std::unordered_set",
        "std::unordered_multiset"}) {
    EXPECT_TRUE(table.classMember(container, "starts", "begin")) << container;
    EXPECT_TRUE(table.classMember(container, "ends", "cend")) << container;
    EXPECT_TRUE(table.classMember(container, "searches", "erase")) << container;
    EXPECT_TRUE(table.classMember(container, "places", "emplace")) << container;
    EXPECT_TRUE(table.classMember(container, "puts", "insert")) << container;
    EXPECT_TRUE(table.classMember(container, "removes", "erase")) << container;
  }
  EXPECT_TRUE(table.classMember("std::map", "searches", "lower_bound"));
  EXPECT_TRUE(table.classMember("std::map", "rstarts", "rbegin"));
  EXPECT_TRUE(table.classMember("std::map", "rends", "rend"));
  EXPECT_TRUE(table.classMember("std::map", "keyed", "find"));
  EXPECT_TRUE(table.classMember("std::unordered_map", "keyed", "find"));
  EXPECT_FALSE(table.classMember("std::multimap", "keyed", "find"));
  // RFC 0045, amendment 29.
  EXPECT_TRUE(table.classMember("std::list", "nonempty", "pop_front"));
  EXPECT_FALSE(table.classMember("std::list", "nonempty", "push_front"));
  EXPECT_TRUE(table.classMember("std::vector", "nonempty", "back"));
  EXPECT_TRUE(table.classIs("std::vector", "indexes"));
  EXPECT_FALSE(table.classIs("std::map", "indexes"));
  // Amendment 30.
  EXPECT_TRUE(table.classMember("std::unordered_set", "unchecked", "begin"));
  EXPECT_FALSE(table.classMember("std::unordered_set", "unchecked", "find"));
  EXPECT_TRUE(table.classIs("std::slice_array", "unhardened"));
  EXPECT_FALSE(table.classIs("std::valarray", "unhardened"));
  EXPECT_TRUE(table.classIs("std::valarray", "indexes"));
  EXPECT_TRUE(table.classMember("std::unique_ptr", "elements", "get"));
  EXPECT_TRUE(table.classMember("std::shared_ptr", "elements", "get"));
  EXPECT_TRUE(table.classMember("std::unique_ptr", "unchecked", "operator[]"));
  EXPECT_TRUE(table.functionIs("std::make_shared", "counts"));
  EXPECT_FALSE(table.functionIs("std::make_unique", "counts"));
  EXPECT_TRUE(table.classIs("std::pair", "positions"));
  EXPECT_FALSE(table.classIs("std::vector", "positions"));
  EXPECT_FALSE(table.classMember("std::unordered_set", "searches", "extract"));
  EXPECT_TRUE(table.classMember("std::span", "starts", "begin"));
  EXPECT_TRUE(table.classMember("std::array", "ends", "end"));
  EXPECT_TRUE(
      table.classMember("std::forward_list", "searches", "erase_after"));
  EXPECT_TRUE(table.functionIs("std::find_if", "searches"));
  EXPECT_TRUE(table.functionIs("std::ranges::lower_bound", "searches"));
  EXPECT_FALSE(table.functionIs("std::max_element", "searches"));
  EXPECT_TRUE(table.functionIs("std::begin", "starts"));
  EXPECT_TRUE(table.functionIs("std::ranges::end", "ends"));
  // §5: which stay between the iterators that they are given.
  EXPECT_TRUE(table.functionIs("std::find_if", "walks"));
  EXPECT_TRUE(table.functionIs("std::ranges::count_if", "walks"));
  EXPECT_TRUE(table.functionIs("std::accumulate", "walks"));
  for (const std::string leaves :
       {"std::sort", "std::nth_element", "std::partial_sort", "std::make_heap",
        "std::pop_heap", "std::copy", "std::transform", "std::equal",
        "std::mismatch", "std::ranges::sort"})
    EXPECT_FALSE(table.functionIs(leaves, "walks")) << leaves;
  EXPECT_TRUE(table.classIs("std::ranges::join_view", "flattens"));
  EXPECT_TRUE(table.classIs("std::ranges::join_with_view", "flattens"));
  EXPECT_FALSE(table.classIs("std::ranges::filter_view", "flattens"));
  EXPECT_TRUE(table.classMember("std::vector", "makes", "emplace_back"));
  EXPECT_FALSE(table.classMember("std::vector", "makes", "insert"));
  // Which additions leave the other elements alone (RFC 0044 §6,
  // amendment 21).
  EXPECT_TRUE(table.classMember("std::map", "adds", "operator[]"));
  EXPECT_TRUE(table.classMember("std::list", "adds", "push_back"));
  EXPECT_FALSE(table.classMember("std::map", "adds", "insert_or_assign"));
  EXPECT_FALSE(table.classMember("std::unordered_map", "adds", "insert"));
  EXPECT_TRUE(table.classMember("std::unordered_map", "rehashes", "insert"));
  EXPECT_FALSE(table.classMember("std::vector", "adds", "push_back"));
  EXPECT_FALSE(table.classMember("std::vector", "rehashes", "push_back"));
  // Which only link the elements in another order (amendment 27).
  EXPECT_TRUE(table.classMember("std::list", "reorders", "sort"));
  EXPECT_TRUE(table.classMember("std::forward_list", "reorders", "reverse"));
  EXPECT_FALSE(table.classMember("std::list", "reorders", "remove"));
  // What only moves elements, and what a pointer owns apart from them (RFC
  // 0052, amendments 17 and 18).
  EXPECT_TRUE(table.classIs("std::unique_ptr", "apart"));
  EXPECT_FALSE(table.classIs("std::vector", "apart"));
  EXPECT_TRUE(table.classMember("std::vector", "moves", "push_back"));
  EXPECT_FALSE(table.classMember("std::vector", "moves", "erase"));
  EXPECT_FALSE(table.classMember("std::vector", "moves", "resize"));
  EXPECT_TRUE(table.classMember("std::vector", "takes", "push_back"));
  EXPECT_FALSE(table.classMember("std::map", "takes", "emplace"));
  EXPECT_TRUE(table.classMember("std::map", "takes", "insert_or_assign"));
  EXPECT_TRUE(
      table.classMember("std::unordered_map", "takes", "insert_or_assign"));
  EXPECT_TRUE(table.functionIs("std::sort", "moves"));
  EXPECT_TRUE(table.functionIs("std::remove", "writes"));
  for (const char *name :
       {"std::uninitialized_copy", "std::uninitialized_copy_n",
        "std::uninitialized_move", "std::uninitialized_move_n",
        "std::ranges::uninitialized_copy", "std::ranges::uninitialized_copy_n",
        "std::ranges::uninitialized_move", "std::ranges::uninitialized_move_n"})
    EXPECT_TRUE(table.functionIs(name, "fills")) << name;
  for (const char *name :
       {"std::uninitialized_fill", "std::uninitialized_fill_n",
        "std::ranges::uninitialized_fill", "std::ranges::uninitialized_fill_n"})
    EXPECT_TRUE(table.functionIs(name, "writes")) << name;
  EXPECT_TRUE(table.functionIs("std::copy", "fills"));
  EXPECT_TRUE(table.functionIs("std::lock", "locks"));
  EXPECT_TRUE(table.classIs("std::defer_lock_t", "deferred"));
  EXPECT_FALSE(table.classIs("std::adopt_lock_t", "deferred"));
  EXPECT_TRUE(table.classIs("std::optional", "nullable"));
  EXPECT_FALSE(table.classIs("std::vector", "nullable"));
  EXPECT_TRUE(table.classIs("std::unique_ptr", "empties"));
  EXPECT_TRUE(table.classIs("std::shared_ptr", "empties"));
  EXPECT_TRUE(table.classIs("std::weak_ptr", "empties"));
  EXPECT_FALSE(table.classIs("std::optional", "empties"));
  EXPECT_TRUE(table.classIs("std::variant", "alternatives"));
  EXPECT_FALSE(table.classIs("std::tuple", "alternatives"));
  EXPECT_TRUE(table.classIs("std::tuple", "values"));
  EXPECT_TRUE(table.classIs("std::vector", "values"));
  EXPECT_FALSE(table.classIs("std::reverse_iterator", "values"));
  EXPECT_FALSE(table.classIs("std::function", "values"));
  EXPECT_TRUE(table.classIs("std::move_iterator", "consumes"));
  EXPECT_FALSE(table.classIs("std::reverse_iterator", "consumes"));
  EXPECT_TRUE(table.functionIs("std::find", "reads"));
  EXPECT_TRUE(table.classIs("std::recursive_mutex", "lock"));
  EXPECT_TRUE(table.classIs("std::recursive_mutex", "reenters"));
  EXPECT_FALSE(table.classIs("std::mutex", "reenters"));
  for (const char *name : {"std::mutex", "std::timed_mutex",
                           "std::shared_mutex", "std::shared_timed_mutex"})
    EXPECT_TRUE(table.classIs(name, "lock")) << name;
  for (const char *name :
       {"std::lock_guard", "std::scoped_lock", "std::unique_lock"}) {
    EXPECT_TRUE(table.classIs(name, "guard")) << name;
    EXPECT_FALSE(table.classIs(name, "guard(shared)")) << name;
  }
  EXPECT_TRUE(table.classIs("std::shared_lock", "guard(shared)"));
  EXPECT_TRUE(table.classMember("std::unique_lock", "resets", "unlock"));
  EXPECT_TRUE(table.classMember("std::unique_lock", "locks", "lock"));
  EXPECT_FALSE(table.classMember("std::unique_lock", "locks", "try_lock"));
  for (const char *name : {"std::unique_lock", "std::shared_lock"})
    for (const char *member :
         {"owns_lock", "try_lock", "try_lock_for", "try_lock_until"})
      EXPECT_TRUE(table.classMember(name, "holds", member)) << name << member;
  EXPECT_FALSE(table.classMember("std::unique_lock", "holds", "lock"));
  for (const char *name : {"std::defer_lock_t", "std::try_to_lock_t",
                           "std::chrono::duration", "std::chrono::time_point"})
    EXPECT_TRUE(table.classIs(name, "deferred")) << name;
  EXPECT_FALSE(table.classIs("std::adopt_lock_t", "deferred"));
  EXPECT_TRUE(table.classMember("std::future", "joins", "get"));
  EXPECT_TRUE(table.classIs("std::enable_shared_from_this", "shareable"));
  EXPECT_TRUE(table.classIs("std::execution::parallel_policy", "spawns"));
  for (const char *name :
       {"std::atomic", "std::atomic_flag", "std::condition_variable",
        "std::condition_variable_any", "std::once_flag", "std::stop_source",
        "std::stop_token", "std::latch", "std::barrier",
        "std::counting_semaphore"})
    EXPECT_TRUE(table.classIs(name, "shareable")) << name;
  EXPECT_FALSE(table.classIs("std::vector", "shareable"));
  EXPECT_TRUE(table.classIs("weavec::cell", "unsynchronized"));
  // Its amendment 57: parts of one array.
  EXPECT_TRUE(table.functionIs("weavec::split_at", "halves"));
  EXPECT_TRUE(table.functionIs("weavec::chunk", "part"));
  EXPECT_TRUE(table.functionIs("weavec::chunks", "parts"));
  for (const char *name :
       {"weavec::split_at", "weavec::chunk", "weavec::chunks"}) {
    EXPECT_TRUE(table.functionIs(name, "reads")) << name;
    EXPECT_TRUE(table.functionIs(name, "reaches")) << name;
  }
  EXPECT_TRUE(table.functionIs("std::min", "least"));
  EXPECT_FALSE(table.functionIs("std::max", "least"));
  EXPECT_TRUE(table.functionIs("std::getline", "refills"));
  for (const char *name : {"std::replace", "std::replace_copy",
                           "std::ranges::replace", "std::ranges::replace_copy"})
    EXPECT_TRUE(table.functionIs(name, "replaces")) << name;
  EXPECT_FALSE(table.functionIs("std::replace_if", "replaces"));
  for (const char *name :
       {"std::next", "std::prev", "std::ranges::next", "std::ranges::prev"})
    EXPECT_TRUE(table.functionIs(name, "steps")) << name;
  EXPECT_FALSE(table.functionIs("std::advance", "steps"));
  // (Amendment 263.)
  EXPECT_TRUE(table.functionIs("std::prev", "backward"));
  EXPECT_TRUE(table.functionIs("std::ranges::prev", "backward"));
  EXPECT_FALSE(table.functionIs("std::next", "backward"));
  for (const char *name :
       {"std::vector", "std::deque", "std::array", "std::span"}) {
    EXPECT_TRUE(table.classMember(name, "first", "front")) << name;
    EXPECT_TRUE(table.classMember(name, "last", "back")) << name;
    EXPECT_TRUE(table.classMember(name, "extent", "size")) << name;
    EXPECT_TRUE(table.classMember(name, "element", "at")) << name;
  }
  EXPECT_TRUE(table.classMember("std::vector", "cuts", "erase"));
  EXPECT_FALSE(table.classMember("std::deque", "cuts", "erase"));
  EXPECT_TRUE(table.classMember("std::map", "element", "at"));
  EXPECT_TRUE(table.classMember("std::unordered_map", "element", "at"));
  EXPECT_FALSE(table.classMember("std::vector", "element", "assign"));
  EXPECT_TRUE(table.classMember("std::span", "heads", "first"));
  EXPECT_TRUE(table.classMember("std::span", "tails", "subspan"));
  std::string error;
  const auto parsed =
      LibrarySpec::parse("class a : thread, joins(j, k), detaches(d);\n"
                         "class b : guard(shared), lock, shareable;\n"
                         "function c::d : spawns;\n"
                         "function c::e : fresh;\n"
                         "function c::f : makes, reads;\n"
                         "class c::g : inserts;\n"
                         "class c::h : caches, adds(i, operator[]);\n"
                         "f () -> int spawns unshared;\n",
                         error);
  ASSERT_TRUE(parsed.has_value()) << error;
  EXPECT_TRUE(parsed->classMember("a", "joins", "k"));
  EXPECT_TRUE(parsed->classIs("b", "guard"));
  EXPECT_TRUE(parsed->classIs("b", "guard(shared)"));
  EXPECT_TRUE(parsed->functionIs("c::d", "spawns"));
  EXPECT_TRUE(parsed->functionIs("c::e", "fresh"));
  EXPECT_FALSE(parsed->functionIs("c::e", "spawns"));
  EXPECT_TRUE(parsed->functionIs("c::f", "makes"));
  EXPECT_TRUE(parsed->functionIs("c::f", "reads"));
  EXPECT_TRUE(parsed->classIs("c::g", "inserts"));
  EXPECT_TRUE(parsed->classIs("c::h", "caches"));
  EXPECT_TRUE(parsed->classMember("c::h", "adds", "operator[]"));
  EXPECT_FALSE(LibrarySpec::parse("class a : adds(operator);\n", error));
  ASSERT_EQ(parsed->entries().size(), 1U);
  EXPECT_TRUE(parsed->entries()[0].spawns);
  EXPECT_TRUE(parsed->entries()[0].unshared);
  EXPECT_FALSE(LibrarySpec::parse("function f : erased;\n", error));
  EXPECT_NE(error.find("expected 'spawns', 'fresh', 'makes', 'reads', 'moves'"),
            std::string::npos)
      << error;
  EXPECT_FALSE(LibrarySpec::parse("class a : guard(exclusive);\n", error));
  EXPECT_FALSE(LibrarySpec::parse("f () -> int spawns spawns;\n", error));
}

// RFC 0051 §4.3: the rows that register a signal handler.
TEST(LibrarySpecTest, RowsNameSignalHandlers) {
  const LibrarySpec &table = LibrarySpec::shipped();
  for (const char *name :
       {"signal", "sigaction", "bsd_signal", "sigset", "sigvec"}) {
    const LibraryEntry *entry = table.find(name);
    ASSERT_NE(entry, nullptr) << name;
    EXPECT_TRUE(entry->handler) << name;
  }
  EXPECT_FALSE(table.find("sigemptyset")->handler);
  std::string error;
  const auto parsed = LibrarySpec::parse("f (int) -> int handler;\n", error);
  ASSERT_TRUE(parsed.has_value()) << error;
  EXPECT_TRUE(parsed->entries()[0].handler);
  EXPECT_FALSE(LibrarySpec::parse("f () -> int handler handler;\n", error));
  EXPECT_NE(error.find("duplicate clause 'handler'"), std::string::npos)
      << error;
}

TEST(LibrarySpecTest, IntegerResultsThatStopInAString) {
  const LibrarySpec &table = LibrarySpec::shipped();
  const auto stops = [&](const char *name) {
    const LibraryEntry *entry = table.find(name);
    EXPECT_NE(entry, nullptr) << name;
    return entry != nullptr ? entry->stopsWithin() : std::nullopt;
  };
  for (const char *name : {"strlen", "strnlen", "strspn", "strcspn", "wcslen"})
    EXPECT_EQ(stops(name), 0U) << name;
  // The length of what it copied from.
  EXPECT_EQ(stops("strlcpy"), 1U);
  for (const char *name : {"strcmp", "strchr", "atoi", "memcmp", "strcoll",
                           "strlcat", "snprintf", "scandir"})
    EXPECT_FALSE(stops(name).has_value()) << name;
}

TEST(LibrarySpecTest, OverloadsFollowTheArity) {
  const LibrarySpec &spec = LibrarySpec::shipped();
  // glibc's pthread_setname_np(thread, name); macOS's pthread_setname_np(name).
  const auto glibc = spec.lookup("pthread_setname_np", 2);
  ASSERT_TRUE(glibc.has_value());
  EXPECT_EQ(glibc->entry->params.size(), 2U);
  EXPECT_TRUE(glibc->entry->params[1].string);
  const auto darwin = spec.lookup("pthread_setname_np", 1);
  ASSERT_TRUE(darwin.has_value());
  EXPECT_EQ(darwin->entry->params.size(), 1U);
  EXPECT_TRUE(darwin->entry->params[0].string);
  // An arity no row has takes the first; a variadic row takes more.
  EXPECT_EQ(spec.lookup("pthread_setname_np", 3)->entry, glibc->entry);
  EXPECT_EQ(spec.lookup("printf", 5)->entry->name, "printf");
}

TEST(LibrarySpecTest, NumberParsersHaveWrappers) {
  for (const char *name :
       {"atoi", "atol", "atoll", "atof", "strtol", "strtoll", "strtoul",
        "strtoull", "strtod", "strtof", "strtold", "strtoimax", "strtoumax"}) {
    const LibraryEntry *entry = LibrarySpec::shipped().find(name);
    ASSERT_NE(entry, nullptr) << name;
    ASSERT_TRUE(entry->wrapper.has_value()) << name;
    EXPECT_EQ(entry->wrapper->name, name);
  }
}

//===----------------------------------------------------------------------===//
// Every row, independently
//===----------------------------------------------------------------------===//

// Heap allocation: every heap result may fail, is released by free, and
// carries its §11 zero-initialization decision.
static constexpr auto HeapExpectations = std::to_array<Expectation>({
    // RFC 0043 §2: the allocations give an owner.
    {"malloc", "int", "ptr owned", "typed=take/0"},
    {"calloc", "int, int", "ptr owned", "typed=calloc_typed/0"},
    // RFC 0045 §2: C++'s allocation functions are typed in a fast unit.
    {"_Znwm", "int", "ptr owned", "typed=take/1"},
    {"_Znam", "int", "ptr owned", "typed=take/2"},
    {"_ZnwmRKSt9nothrow_t", "int, other", "ptr owned", "typed=take/5"},
    {"_ZnamRKSt9nothrow_t", "int, other", "ptr owned", "typed=take/6"},
    {"aligned_alloc", "int, int", "ptr owned", ""},
    {"valloc", "int", "ptr owned", ""},
    // RFC 0040 §5.5: releases with their sites.
    {"free", "none nullable releases", "void", "wrapper=free_at typed=give/0"},
    {"free_sized", "none nullable releases, int", "void",
     "wrapper=free_sized_at"},
    {"free_aligned_sized", "none nullable releases, int, int", "void",
     "wrapper=free_aligned_sized_at"},
    // RFC 0055 §3 (D3): a block keeps its type through `realloc`.
    {"realloc", "none nullable reallocs, int", "ptr owned",
     "wrapper=realloc_at typed=realloc_typed/0"},
    {"reallocf", "none nullable reallocs, int", "ptr owned",
     "wrapper=reallocf_at"},
    {"reallocarray", "none nullable reallocs, int, int", "ptr owned",
     "wrapper=reallocarray_at"},
    {"_ZdlPv", "none nullable releases", "void",
     "wrapper=delete_at typed=give/1"},
    {"_ZdlPvm", "none nullable releases, int", "void",
     "wrapper=delete_sized_at typed=give/1"},
    {"_ZdaPv", "none nullable releases", "void",
     "wrapper=delete_array_at typed=give/2"},
    {"_ZdaPvm", "none nullable releases, int", "void",
     "wrapper=delete_array_sized_at typed=give/2"},
    {"posix_memalign", "W bytes=8 owner== 0, int, int", "int", ""},
    {"canonicalize_file_name", "R str nullable", "ptr owned", ""},
    {"realpath", "R str nullable, W nullable", "ptr of=a1 owned if a1=null",
     "wrapper=realpath chk=__realpath_chk:0/1/size"},
    {"strdup", "R str", "ptr owned str", "typed=strdup_typed/8"},
    {"strndup", "R bytes=min(a1,strlen(a0)+1) nullable-if=a1, int",
     "ptr owned str", "typed=strndup_typed/8"},
    {"wcsdup", "R str", "ptr owned", "wide"},
    {"asprintf", "W bytes=8 owner>= 0, R str, ...", "int",
     "printf=1/2 wrapper=asprintf chk=__asprintf_chk:0/_/1/2"},
    {"vasprintf", "W bytes=8 owner>= 0, R str, other", "int",
     "printf=1/2 wrapper=vasprintf chk=__vasprintf_chk:0/_/1/2"},
    {"getline", "RW bytes=8 nullable owner, RW nullable, RW", "int",
     "wrapper=getline"},
    {"getdelim", "RW bytes=8 nullable owner, RW nullable, int, RW", "int",
     "wrapper=getdelim chk=__getdelim:0/1/2/3"},
    {"tempnam", "R str nullable, R str nullable", "ptr owned", ""},
    {"getcwd", "W bytes=a1 nullable, int", "ptr of=a0 owned if a0=null",
     "chk=__getcwd_chk:0/1/size"},
    {"backtrace", "W bytes=a1*8, int", "int", ""},
    {"backtrace_symbols", "R bytes=a1*8, int", "ptr owned", ""},
    {"backtrace_symbols_fd", "R bytes=a1*8, int, int", "void", ""},
});

// <string.h>, <strings.h>: C17 7.24, POSIX, glibc and BSD extensions.
static constexpr auto StringExpectations = std::to_array<Expectation>({
    {"memcpy", "W bytes=a2 nullable-if=a2, R bytes=a2 nullable-if=a2, int",
     "ptr is=a0",
     "disjoint=0/1/a2 copies=a1 chk=__builtin___memcpy_chk:0/1/2/size "
     "chk=__memcpy_chk:0/1/2/size"},
    {"memmove", "W bytes=a2 nullable-if=a2, R bytes=a2 nullable-if=a2, int",
     "ptr is=a0",
     "copies=a1 chk=__builtin___memmove_chk:0/1/2/size "
     "chk=__memmove_chk:0/1/2/size"},
    {"memset", "W bytes=a2 nullable-if=a2, int, int", "ptr is=a0",
     "fills=a1 chk=__builtin___memset_chk:0/1/2/size "
     "chk=__memset_chk:0/1/2/size"},
    {"memset_explicit", "W bytes=a2 nullable-if=a2, int, int", "ptr is=a0",
     "fills=a1"},
    {"memcmp", "R bytes=a2 nullable-if=a2, R bytes=a2 nullable-if=a2, int",
     "int", ""},
    {"memchr", "R scan=1 bytes=a2 nullable-if=a2, int, int", "ptr of=a0", ""},
    {"memrchr", "R bytes=a2 nullable-if=a2, int, int", "ptr of=a0", ""},
    {"rawmemchr", "R scan=1, int", "ptr of=a0", ""},
    {"memmem", "R bytes=a1 nullable-if=a1, int, R bytes=a3 nullable-if=a3, int",
     "ptr of=a0", ""},
    {"mempcpy", "W bytes=a2 nullable-if=a2, R bytes=a2 nullable-if=a2, int",
     "ptr of=a0",
     "disjoint=0/1/a2 copies=a1 chk=__builtin___mempcpy_chk:0/1/2/size "
     "chk=__mempcpy_chk:0/1/2/size"},
    {"memccpy",
     "W bytes=min(a3,strlen(a1)+1) nullable-if=a3, R "
     "bytes=min(a3,strlen(a1)+1) nullable-if=a3, int, int",
     "ptr of=a0",
     "disjoint=0/1/min(a3,strlen(a1)+1) "
     "chk=__builtin___memccpy_chk:0/1/2/3/size"},
    {"strcpy", "W bytes=strlen(a1)+1, R str", "ptr is=a0",
     "disjoint=0/1/strlen(a1)+1 wrapper=strcpy "
     "chk=__builtin___strcpy_chk:0/1/size chk=__strcpy_chk:0/1/size"},
    {"strncpy",
     "W bytes=a2 nullable-if=a2, R bytes=min(a2,strlen(a1)+1) nullable-if=a2, "
     "int",
     "ptr is=a0",
     "disjoint=0/1/min(a2,strlen(a1)+1) chk=__builtin___strncpy_chk:0/1/2/size "
     "chk=__strncpy_chk:0/1/2/size"},
    {"stpcpy", "W bytes=strlen(a1)+1, R str", "ptr of=a0",
     "disjoint=0/1/strlen(a1)+1 wrapper=stpcpy "
     "chk=__builtin___stpcpy_chk:0/1/size chk=__stpcpy_chk:0/1/size "
     "chk=__stpcpy:0/1"},
    {"stpncpy",
     "W bytes=a2 nullable-if=a2, R bytes=min(a2,strlen(a1)+1) nullable-if=a2, "
     "int",
     "ptr of=a0",
     "disjoint=0/1/min(a2,strlen(a1)+1) chk=__builtin___stpncpy_chk:0/1/2/size "
     "chk=__stpncpy_chk:0/1/2/size "
     "chk=__stpncpy:0/1/2"},
    {"strcat", "RW str bytes=strlen(a0)+strlen(a1)+1, R str", "ptr is=a0",
     "disjoint=0/1/strlen(a0)+strlen(a1)+1 wrapper=strcat "
     "chk=__builtin___strcat_chk:0/1/size chk=__strcat_chk:0/1/size"},
    {"strncat",
     "RW str bytes=strlen(a0)+min(a2,strlen(a1))+1, R "
     "bytes=min(a2,strlen(a1)+1) nullable-if=a2, int",
     "ptr is=a0",
     "disjoint=0/1/strlen(a0)+min(a2,strlen(a1))+1 "
     "chk=__builtin___strncat_chk:0/1/2/size chk=__strncat_chk:0/1/2/size"},
    {"strlcpy", "W bytes=a2 nullable-if=a2, R str, int", "int value=strlen(a1)",
     "disjoint=0/1/min(a2,strlen(a1)+1) chk=__builtin___strlcpy_chk:0/1/2/size "
     "chk=__strlcpy_chk:0/1/2/size"},
    {"strlcat", "RW bytes=a2 nullable-if=a2, R str, int", "int",
     "chk=__builtin___strlcat_chk:0/1/2/size chk=__strlcat_chk:0/1/2/size"},
    {"strlen", "R str", "int value=strlen(a0)", ""},
    {"strnlen", "R bytes=min(a1,strlen(a0)+1) nullable-if=a1, int",
     "int value=min(a1,strlen(a0))", ""},
    {"strcmp", "R str, R str", "int", "wrapper=strcmp"},
    {"strncmp",
     "R bytes=min(a2,strlen(a0)+1) nullable-if=a2, R "
     "bytes=min(a2,strlen(a1)+1) nullable-if=a2, int",
     "int", "wrapper=strncmp"},
    {"strcoll", "R str, R str", "int", ""},
    {"strcoll_l", "R str, R str, none nullable", "int", ""},
    {"strxfrm", "W bytes=a2 nullable-if=a2, R str, int", "int", ""},
    {"strxfrm_l", "W bytes=a2 nullable-if=a2, R str, int, none nullable", "int",
     ""},
    {"strverscmp", "R str, R str", "int", ""},
    {"strchr", "R str scan=1, int", "ptr of=a0", ""},
    {"strrchr", "R str, int", "ptr of=a0", ""},
    {"strchrnul", "R str scan=1, int", "ptr of=a0", ""},
    {"strstr", "R scan=strlen(a1), R str", "ptr of=a0", ""},
    {"strcasestr", "R scan=strlen(a1), R str", "ptr of=a0", ""},
    {"strpbrk", "R scan=1, R str", "ptr of=a0", ""},
    {"strspn", "R scan=1, R str", "int", ""},
    {"strcspn", "R scan=1, R str", "int", ""},
    {"strtok", "RW str nullable, R str", "ptr of=a0", "unshared=strtok_r"},
    {"strtok_r", "RW str nullable, R str, RW bytes=8 into=a0", "ptr of=a0",
     "chk=__strtok_r:0/1/2"},
    {"strsep", "RW, R str", "ptr of=a0", ""},
    {"strerror", "int", "ptr str", "unshared=std::generic_category"},
    {"strerror_r", "int, W bytes=a2 nullable-if=a2, int", "ptr of=a1", ""},
    {"strerror_r#2", "int, W bytes=a2 nullable-if=a2, int", "int", ""},
    {"explicit_bzero", "W bytes=a1 nullable-if=a1, int", "void",
     "fills=0 chk=__explicit_bzero_chk:0/1/size"},
    {"memset_s", "W bytes=min(a1,a3) nullable, int, int, int", "int",
     "fills=a2"},
    {"bzero", "W bytes=a1 nullable-if=a1, int", "void", "fills=0"},
    {"bcopy", "R bytes=a2 nullable-if=a2, W bytes=a2 nullable-if=a2, int",
     "void", "copies=a0"},
    {"bcmp", "R bytes=a2 nullable-if=a2, R bytes=a2 nullable-if=a2, int", "int",
     "chk=__memcmpeq:0/1/2"},
    {"index", "R str scan=1, int", "ptr of=a0", ""},
    {"rindex", "R str, int", "ptr of=a0", ""},
    {"strcasecmp", "R str, R str", "int", "wrapper=strcasecmp"},
    {"strncasecmp",
     "R bytes=min(a2,strlen(a0)+1) nullable-if=a2, R "
     "bytes=min(a2,strlen(a1)+1) nullable-if=a2, int",
     "int", "wrapper=strncasecmp"},
    {"strcasecmp_l", "R str, R str, none nullable", "int", ""},
    {"strncasecmp_l",
     "R bytes=min(a2,strlen(a0)+1) nullable-if=a2, R "
     "bytes=min(a2,strlen(a1)+1) nullable-if=a2, int, none nullable",
     "int", ""},
});

// <stdio.h>: C17 7.21, POSIX and glibc/BSD extensions. Streams are read and
// written by every operation except the pure queries.
static constexpr auto StdioExpectations = std::to_array<Expectation>({
    {"fopen", "R str, R str", "ptr owned=fclose", ""},
    {"fdopen", "int, R str", "ptr owned=fclose", ""},
    {"freopen", "R str nullable, R str, RW", "ptr is=a2", ""},
    {"fmemopen", "W bytes=a1 nullable, int, R str", "ptr owned=fclose over=a0",
     ""},
    {"open_memstream", "W bytes=8 owner!= 0/free, W",
     "ptr owned=fclose over=a0", ""},
    {"popen", "R str, R str", "ptr owned=pclose", ""},
    {"fflush", "RW nullable", "int", ""},
    {"fpurge", "RW", "int", ""},
    {"setvbuf", "RW, W bytes=a3 nullable kept, int, int", "int", ""},
    {"setbuf", "RW, W bytes=1024 nullable kept", "void", ""},
    {"setbuffer", "RW, W bytes=a2 nullable kept, int", "void", ""},
    {"setlinebuf", "RW", "void", ""},
    {"fileno", "R", "int", ""},
    {"fileno_unlocked", "R", "int", ""},
    {"feof", "R", "int", ""},
    {"ferror", "R", "int", ""},
    {"clearerr", "RW", "void", ""},
    {"fseek", "RW, int, int", "int", ""},
    {"fseeko", "RW, int, int", "int", ""},
    {"ftell", "R", "int", ""},
    {"ftello", "R", "int", ""},
    {"rewind", "RW", "void", ""},
    {"fgetpos", "RW, W", "int", ""},
    {"fsetpos", "RW, R", "int", ""},
    {"flockfile", "RW", "void", ""},
    {"funlockfile", "RW", "void", ""},
    {"ftrylockfile", "RW", "int", ""},
    {"fgetc", "RW", "int", ""},
    {"getc", "RW", "int", ""},
    {"getc_unlocked", "RW", "int", ""},
    {"ungetc", "int, RW", "int", ""},
    {"fputc", "int, RW", "int", ""},
    {"putc", "int, RW", "int", ""},
    {"putc_unlocked", "int, RW", "int", ""},
    {"fgets", "W bytes=a1 nullable-if=a1, int, RW", "ptr of=a0",
     "chk=__fgets_chk:0/size/1/2"},
    {"gets", "W", "ptr of=a0", "wrapper=gets chk=__gets_chk:0/size"},
    {"fgetln", "RW, W", "ptr", ""},
    {"fread", "W bytes=a1*a2 nullable-if=a1*a2, int, int, RW", "int",
     "chk=__fread_chk:0/size/1/2/3"},
    {"fread_unlocked", "W bytes=a1*a2 nullable-if=a1*a2, int, int, RW", "int",
     "chk=__fread_unlocked_chk:0/size/1/2/3"},
    {"fwrite", "R bytes=a1*a2 nullable-if=a1*a2, int, int, RW", "int", ""},
    {"fwrite_unlocked", "R bytes=a1*a2 nullable-if=a1*a2, int, int, RW", "int",
     ""},
    {"puts", "R str nullable", "int", ""},
    {"fputs", "R str nullable, RW", "int", ""},
    {"perror", "R str nullable", "void", ""},
    {"printf", "R str, ...", "int",
     "printf=0/1 wrapper=printf chk=__builtin___printf_chk:_/0/1 "
     "chk=__printf_chk:_/0/1"},
    {"fprintf", "RW, R str, ...", "int",
     "printf=1/2 wrapper=fprintf "
     "chk=__builtin___fprintf_chk:0/_/1/2 "
     "chk=__fprintf_chk:0/_/1/2"},
    {"dprintf", "int, R str, ...", "int",
     "printf=1/2 wrapper=dprintf chk=__dprintf_chk:0/_/1/2"},
    {"sprintf", "W, R str, ...", "int",
     "printf=1/2 wrapper=sprintf chk=__builtin___sprintf_chk:0/_/size/1/2 "
     "chk=__sprintf_chk:0/_/size/1/2"},
    {"snprintf", "W bytes=a1 nullable-if=a1, int, R str, ...", "int",
     "printf=2/3 wrapper=snprintf chk=__builtin___snprintf_chk:0/1/_/size/2/3 "
     "chk=__snprintf_chk:0/1/_/size/2/3"},
    {"vprintf", "R str, other", "int",
     "printf=0/1 wrapper=vprintf chk=__builtin___vprintf_chk:_/0/1 "
     "chk=__vprintf_chk:_/0/1"},
    {"vfprintf", "RW, R str, other", "int",
     "printf=1/2 wrapper=vfprintf "
     "chk=__builtin___vfprintf_chk:0/_/1/2 "
     "chk=__vfprintf_chk:0/_/1/2"},
    {"vdprintf", "int, R str, other", "int",
     "printf=1/2 wrapper=vdprintf chk=__vdprintf_chk:0/_/1/2"},
    {"vsprintf", "W, R str, other", "int",
     "printf=1/2 wrapper=vsprintf chk=__builtin___vsprintf_chk:0/_/size/1/2 "
     "chk=__vsprintf_chk:0/_/size/1/2"},
    {"vsnprintf", "W bytes=a1 nullable-if=a1, int, R str, other", "int",
     "printf=2/3 wrapper=vsnprintf "
     "chk=__builtin___vsnprintf_chk:0/1/_/size/2/3 "
     "chk=__vsnprintf_chk:0/1/_/size/2/3"},
    {"scanf", "R str, ...", "int",
     "scanf=0/1 wrapper=scanf chk=__isoc99_scanf:0/1 chk=__isoc23_scanf:0/1"},
    {"fscanf", "RW, R str, ...", "int",
     "scanf=1/2 wrapper=fscanf chk=__isoc99_fscanf:0/1/2 "
     "chk=__isoc23_fscanf:0/1/2"},
    {"sscanf", "R str, R str, ...", "int",
     "scanf=1/2 wrapper=sscanf chk=__isoc99_sscanf:0/1/2 "
     "chk=__isoc23_sscanf:0/1/2"},
    {"vscanf", "R str, other", "int",
     "scanf=0/1 wrapper=vscanf chk=__isoc99_vscanf:0/1 "
     "chk=__isoc23_vscanf:0/1"},
    {"vfscanf", "RW, R str, other", "int",
     "scanf=1/2 wrapper=vfscanf chk=__isoc99_vfscanf:0/1/2 "
     "chk=__isoc23_vfscanf:0/1/2"},
    {"vsscanf", "R str, R str, other", "int",
     "scanf=1/2 wrapper=vsscanf chk=__isoc99_vsscanf:0/1/2 "
     "chk=__isoc23_vsscanf:0/1/2"},
    {"remove", "R str", "int", ""},
    {"rename", "R str, R str", "int", ""},
    {"renameat", "int, R str, int, R str", "int", ""},
    {"tmpnam", "W nullable", "ptr of=a0", "unshared=mkstemp"},
    {"ctermid", "W nullable", "ptr of=a0", ""},
});

// <stdlib.h>, <inttypes.h>: conversions, environment, sorting and exit.
static constexpr auto StdlibExpectations = std::to_array<Expectation>({
    {"atoi", "R str", "int", "wrapper=atoi"},
    {"atol", "R str", "int", "wrapper=atol"},
    {"atoll", "R str", "int", "wrapper=atoll"},
    {"atof", "R str", "int", "wrapper=atof"},
    {"strtol", "R str, W bytes=8 nullable into=a0, int", "int",
     "wrapper=strtol chk=__isoc23_strtol:0/1/2"},
    {"strtoll", "R str, W bytes=8 nullable into=a0, int", "int",
     "wrapper=strtoll chk=__isoc23_strtoll:0/1/2"},
    {"strtoul", "R str, W bytes=8 nullable into=a0, int", "int",
     "wrapper=strtoul chk=__isoc23_strtoul:0/1/2"},
    {"strtoull", "R str, W bytes=8 nullable into=a0, int", "int",
     "wrapper=strtoull chk=__isoc23_strtoull:0/1/2"},
    {"strtod", "R str, W bytes=8 nullable into=a0", "int", "wrapper=strtod"},
    {"strtof", "R str, W bytes=8 nullable into=a0", "int", "wrapper=strtof"},
    {"strtold", "R str, W bytes=8 nullable into=a0", "int", "wrapper=strtold"},
    {"gcvt", "other, int, W", "ptr of=a2", "wrapper=gcvt/limit"},
    {"strtoimax", "R str, W bytes=8 nullable into=a0, int", "int",
     "wrapper=strtoimax chk=__isoc23_strtoimax:0/1/2"},
    {"strtoumax", "R str, W bytes=8 nullable into=a0, int", "int",
     "wrapper=strtoumax chk=__isoc23_strtoumax:0/1/2"},
    {"getenv", "R str nullable", "ptr str", ""},
    {"rand", "", "int", "unshared=std::mt19937"},
    {"secure_getenv", "R str", "ptr str", ""},
    {"setenv", "R str nullable, R str, int", "int", "unshared alone"},
    {"unsetenv", "R str nullable", "int", "unshared alone"},
    {"putenv", "R str nullable kept", "int", "unshared alone"},
    {"system", "R str nullable", "int", ""},
    {"qsort", "RW bytes=a1*a2 nullable-if=a1*a2, int, int, fn", "void",
     "permutes=a2"},
    {"qsort_r", "RW bytes=a1*a2 nullable-if=a1*a2, int, int, fn, none nullable",
     "void", "permutes=a2"},
    {"qsort_r#2",
     "RW bytes=a1*a2 nullable-if=a1*a2, int, int, none nullable, fn", "void",
     "permutes=a2"},
    {"bsearch", "none nullable, R bytes=a2*a3 nullable-if=a2*a3, int, int, fn",
     "ptr of=a1", ""},
    {"mblen", "R bytes=min(a1,strlen(a0)+1) nullable, int", "int", ""},
    {"mbtowc", "W nullable, R bytes=min(a2,strlen(a1)+1) nullable, int", "int",
     ""},
    {"wctomb", "W nullable, int", "int", "chk=__wctomb_chk:0/1/size"},
    {"mbstowcs", "W bytes=a2*4 nullable, R bytes=min(a2,strlen(a1)+1), int",
     "int", "chk=__mbstowcs_chk:0/1/2/_"},
    {"wcstombs", "W bytes=a2 nullable, R str, int", "int",
     "chk=__wcstombs_chk:0/1/2/size"},
    {"mkstemp", "RW str", "int", ""},
    {"mkostemp", "RW str, int", "int", ""},
    {"mkstemps", "RW str, int", "int", ""},
    {"mkdtemp", "RW str", "ptr of=a0", ""},
    {"mktemp", "RW str", "ptr of=a0", ""},
    {"rand_r", "RW", "int", ""},
    {"initstate", "int, W bytes=a2 kept, int", "ptr", ""},
    {"setstate", "RW kept", "ptr", ""},
    {"erand48", "RW bytes=6", "int", ""},
    {"nrand48", "RW bytes=6", "int", ""},
    {"jrand48", "RW bytes=6", "int", ""},
    {"seed48", "R bytes=6", "ptr", ""},
    {"lcong48", "R bytes=14", "void", ""},
    {"arc4random_buf", "W bytes=a1, int", "void", ""},
    {"getsubopt", "RW, R, W bytes=8", "int", ""},
    {"a64l", "R str", "int", ""},
    {"getloadavg", "W bytes=min(a1,3)*8 nullable-if=a1, int", "int", ""},
    {"setprogname", "R str", "void", ""},
    {"ptsname_r", "int, W bytes=a2 nullable, int", "int", ""},
});

// <unistd.h>, <fcntl.h>, <sys/stat.h> and friends: POSIX.1-2024.
static constexpr auto UnistdExpectations = std::to_array<Expectation>({
    {"read", "int, W bytes=a2 nullable-if=a2, int", "int",
     "chk=__read_chk:0/1/2/size"},
    {"write", "int, R bytes=a2 nullable-if=a2, int", "int", ""},
    {"pread", "int, W bytes=a2 nullable-if=a2, int, int", "int",
     "chk=__pread_chk:0/1/2/3/size chk=__pread64_chk:0/1/2/3/size"},
    {"pwrite", "int, R bytes=a2 nullable-if=a2, int, int", "int", ""},
    {"pipe", "W bytes=8", "int", ""},
    {"pipe2", "W bytes=8, int", "int", ""},
    {"access", "R str, int", "int", ""},
    {"faccessat", "int, R str, int, int", "int", ""},
    {"unlink", "R str", "int", ""},
    {"unlinkat", "int, R str, int", "int", ""},
    {"rmdir", "R str", "int", ""},
    {"chdir", "R str", "int", ""},
    {"getwd", "W", "ptr of=a0", ""},
    {"readlink", "R str, W bytes=a2 nullable-if=a2, int", "int",
     "chk=__readlink_chk:0/1/2/size"},
    {"readlinkat", "int, R str, W bytes=a3 nullable-if=a3, int", "int",
     "chk=__readlinkat_chk:0/1/2/3/size"},
    {"getxattr", "R str, R str, W bytes=a3 nullable-if=a3, int", "int", ""},
    {"getxattr#2", "R str, R str, W bytes=a3 nullable, int, int, int", "int",
     ""},
    {"lgetxattr", "R str, R str, W bytes=a3 nullable-if=a3, int", "int", ""},
    {"fgetxattr", "int, R str, W bytes=a3 nullable-if=a3, int", "int", ""},
    {"fgetxattr#2", "int, R str, W bytes=a3 nullable, int, int, int", "int",
     ""},
    {"setxattr", "R str, R str, R bytes=a3 nullable-if=a3, int, int", "int",
     ""},
    {"setxattr#2", "R str, R str, R bytes=a3 nullable-if=a3, int, int, int",
     "int", ""},
    {"lsetxattr", "R str, R str, R bytes=a3 nullable-if=a3, int, int", "int",
     ""},
    {"fsetxattr", "int, R str, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"fsetxattr#2", "int, R str, R bytes=a3 nullable-if=a3, int, int, int",
     "int", ""},
    {"listxattr", "R str, W bytes=a2 nullable-if=a2, int", "int", ""},
    {"listxattr#2", "R str, W bytes=a2 nullable, int, int", "int", ""},
    {"llistxattr", "R str, W bytes=a2 nullable-if=a2, int", "int", ""},
    {"flistxattr", "int, W bytes=a2 nullable-if=a2, int", "int", ""},
    {"flistxattr#2", "int, W bytes=a2 nullable, int, int", "int", ""},
    {"removexattr", "R str, R str", "int", ""},
    {"removexattr#2", "R str, R str, int", "int", ""},
    {"lremovexattr", "R str, R str", "int", ""},
    {"fremovexattr", "int, R str", "int", ""},
    {"fremovexattr#2", "int, R str, int", "int", ""},
    {"symlink", "R str, R str", "int", ""},
    {"symlinkat", "R str, int, R str", "int", ""},
    {"link", "R str, R str", "int", ""},
    {"linkat", "int, R str, int, R str, int", "int", ""},
    {"chown", "R str, int, int", "int", ""},
    {"lchown", "R str, int, int", "int", ""},
    {"fchownat", "int, R str, int, int, int", "int", ""},
    {"truncate", "R str, int", "int", ""},
    {"ttyname_r", "int, W bytes=a2 nullable, int", "int",
     "chk=__ttyname_r_chk:0/1/2/size"},
    {"gethostname", "W bytes=a1, int", "int", "chk=__gethostname_chk:0/1/size"},
    {"sethostname", "R bytes=a1, int", "int", ""},
    {"getdomainname", "W bytes=a1, int", "int",
     "chk=__getdomainname_chk:0/1/size"},
    {"getlogin_r", "W bytes=a1, int", "int", "chk=__getlogin_r_chk:0/1/size"},
    {"getopt", "int, RW bytes=a0*8, R str", "int", ""},
    {"execv", "R str, R nullable", "int", ""},
    {"execve", "R str, R nullable, R nullable", "int", ""},
    {"execvp", "R str, R nullable", "int", ""},
    {"execvpe", "R str, R nullable, R nullable", "int", ""},
    {"execl", "R str, R str nullable, ...", "int", ""},
    {"execlp", "R str, R str nullable, ...", "int", ""},
    {"execle", "R str, R str nullable, ...", "int", ""},
    {"fexecve", "int, R nullable, R nullable", "int", ""},
    {"pathconf", "R str, int", "int", ""},
    {"confstr", "int, W bytes=a2 nullable-if=a2, int", "int",
     "chk=__confstr_chk:0/1/2/size"},
    {"chroot", "R str", "int", ""},
    {"getentropy", "W bytes=a1 nullable-if=a1, int", "int", ""},
    {"getgroups", "int, W bytes=a0*4 nullable-if=a0", "int",
     "chk=__getgroups_chk:0/1/size"},
    {"swab", "R bytes=a2 nullable-if=a2, W bytes=a2 nullable-if=a2, int",
     "void", "disjoint=0/1/a2"},
    {"getopt_long", "int, RW bytes=a0*8, R str, R nullable, W nullable", "int",
     ""},
    {"getopt_long_only", "int, RW bytes=a0*8, R str, R nullable, W nullable",
     "int", ""},
    {"open", "R str, int, ...", "int", "chk=__open_2:0/1"},
    {"openat", "int, R str, int, ...", "int", "chk=__openat_2:0/1/2"},
    {"creat", "R str, int", "int", ""},
    {"fcntl", "int, int, ...", "int",
     "requests=a1 w5:flock 6:flock w7:flock 8:flock 9:flock w36:flock "
     "37:flock 38:flock"},
    {"ioctl", "int, int, ...", "int",
     "requests=a1 w21523:winsize w1074295912:winsize 21524:winsize "
     "2148037735:winsize w21531:int w1074030207:int 21537:int "
     "2147772030:int w21519:int w1074033783:int 21520:int 2147775606:int "
     "w21521:int w1074033779:int w35077:int w1074033415:int w21545:int "
     "w21525:int 21526:int 21527:int 21528:int w2147767344:int "
     "1074025521:int "
     "w35091:ifreq w3223349521:ifreq 35092:ifreq 2149607696:ifreq "
     "w35093:ifreq w3223349537:ifreq w35099:ifreq w3223349541:ifreq "
     "w35097:ifreq w3223349539:ifreq w35105:ifreq w3223349555:ifreq "
     "w35088:ifreq w35111:ifreq w35123:ifreq"},
    {"stat", "R str, W", "int", "wrapper=stat"},
    {"fstat", "int, W", "int", "wrapper=fstat"},
    {"lstat", "R str, W", "int", "wrapper=lstat"},
    {"fstatat", "int, R str, W, int", "int", "wrapper=fstatat"},
    {"chmod", "R str, int", "int", ""},
    {"fchmodat", "int, R str, int, int", "int", ""},
    {"mkdir", "R str, int", "int", ""},
    {"mkdirat", "int, R str, int", "int", ""},
    {"mkfifo", "R str, int", "int", ""},
    {"mkfifoat", "int, R str, int", "int", ""},
    {"mknod", "R str, int, int", "int", ""},
    {"mknodat", "int, R str, int, int", "int", ""},
    {"utimensat", "int, R str nullable, R bytes=32 nullable, int", "int", ""},
    {"futimens", "int, R bytes=32 nullable", "int", ""},
    {"statvfs", "R str, W", "int", ""},
    {"fstatvfs", "int, W", "int", ""},
    {"statfs", "R str, W", "int", ""},
    {"fstatfs", "int, W", "int", ""},
    {"utime", "R str, R nullable", "int", ""},
    {"utimes", "R str, R bytes=32 nullable", "int", ""},
    {"futimes", "int, R bytes=32 nullable", "int", ""},
    {"lutimes", "R str, R bytes=32 nullable", "int", ""},
    {"gettimeofday", "W nullable, W nullable", "int", ""},
    {"settimeofday", "R nullable, R nullable", "int", ""},
    {"getitimer", "int, W", "int", ""},
    {"setitimer", "int, R nullable, W nullable", "int", ""},
});

// <dirent.h>, <time.h>, <sys/mman.h>, <dlfcn.h>.
static constexpr auto SystemExpectations = std::to_array<Expectation>({
    {"opendir", "R str", "ptr owned=closedir", ""},
    {"readdir", "RW", "ptr", ""},
    {"readdir_r", "RW, W, W bytes=8", "int", ""},
    {"rewinddir", "RW", "void", ""},
    {"seekdir", "RW, int", "void", ""},
    {"telldir", "R", "int", ""},
    {"dirfd", "R", "int", ""},
    {"scandir", "R str, W bytes=8 owner>= 0, fn, fn", "int", ""},
    {"alphasort", "R, R", "int", ""},
    {"versionsort", "R, R", "int", ""},
    {"time", "W nullable", "int", ""},
    {"mktime", "RW", "int", ""},
    {"timegm", "RW", "int", ""},
    {"asctime", "R", "ptr str", "unshared=std::put_time"},
    {"ctime", "R", "ptr str", "unshared=std::put_time"},
    {"gmtime", "R", "ptr", "unshared=gmtime_r"},
    {"localtime", "R", "ptr", "unshared=localtime_r"},
    {"asctime_r", "R, W bytes=26", "ptr of=a1", ""},
    {"ctime_r", "R, W bytes=26", "ptr of=a1", ""},
    {"gmtime_r", "R, W", "ptr of=a1", "wrapper=gmtime_r"},
    {"localtime_r", "R, W", "ptr of=a1", "wrapper=localtime_r"},
    {"strftime", "W bytes=a1 nullable-if=a1, int, R str, R", "int", ""},
    {"strftime_l", "W bytes=a1 nullable-if=a1, int, R str, R, none nullable",
     "int", ""},
    {"strptime", "R str, R str, W", "ptr of=a0", ""},
    {"timespec_get", "W, int", "int", ""},
    {"timespec_getres", "W nullable, int", "int", ""},
    {"clock_gettime", "int, W", "int", ""},
    {"clock_getres", "int, W nullable", "int", ""},
    {"clock_settime", "int, R", "int", ""},
    {"clock_nanosleep", "int, int, R, W nullable", "int", ""},
    {"nanosleep", "R, W nullable", "int", ""},
    {"timer_create", "int, R nullable, W", "int", ""},
    {"timer_settime", "none nullable, int, R, W nullable", "int", ""},
    {"timer_gettime", "none nullable, W", "int", ""},
    {"mmap", "none nullable, int, int, int, int, int", "ptr owned=munmap",
     "wrapper=mmap"},
    {"munmap", "none nullable releases, int", "int", "wrapper=munmap"},
    {"mincore", "none nullable, int, W nullable-if=a1", "int", ""},
    {"shm_open", "R str, int, int", "int", ""},
    {"shm_unlink", "R str", "int", ""},
    {"memfd_create", "R str, int", "int", ""},
    {"dlopen", "R str nullable, int", "ptr", ""},
    {"dlsym", "none nullable, R str", "ptr", ""},
    {"dladdr", "none nullable, W", "int", ""},
});

// Users and groups, locales, iconv, paths, patterns and messages.
static constexpr auto UsersExpectations = std::to_array<Expectation>({
    {"getpwnam", "R str", "ptr", "unshared=getpwnam_r"},
    {"getpwnam_r", "R str, W, W bytes=a3, int, W bytes=8", "int", ""},
    {"getpwuid_r", "int, W, W bytes=a3, int, W bytes=8", "int", ""},
    {"getgrnam", "R str", "ptr", "unshared=getgrnam_r"},
    {"getgrnam_r", "R str, W, W bytes=a3, int, W bytes=8", "int", ""},
    {"getgrgid_r", "int, W, W bytes=a3, int, W bytes=8", "int", ""},
    {"setgroups", "int, R bytes=a0*4 nullable-if=a0", "int", ""},
    {"initgroups", "R str, int", "int", ""},
    {"setlocale", "int, R str nullable", "ptr str", "unshared alone"},
    {"newlocale", "int, R str nullable, none nullable reallocs",
     "ptr owned=freelocale", ""},
    {"iconv_open", "R str, R str", "ptr", ""},
    {"iconv", "none, RW nullable, RW nullable, RW nullable, RW nullable", "int",
     ""},
    {"basename", "RW str nullable", "ptr of=a0", "chk=__xpg_basename:0"},
    {"dirname", "RW str nullable", "ptr of=a0", ""},
    {"regcomp", "W, R str, int", "int", ""},
    {"regexec", "R, R str, int, W bytes=a2*8 nullable, int", "int", ""},
    {"regerror", "int, R nullable, W bytes=a3 nullable-if=a3, int", "int", ""},
    {"regfree", "RW", "void", ""},
    {"fnmatch", "R str, R str, int", "int", ""},
    {"glob", "R str, int, fn, RW", "int", ""},
    {"globfree", "RW", "void", ""},
    {"wordexp", "R str, RW, int", "int", ""},
    {"wordfree", "RW nullable", "void", ""},
    {"err", "int, R str nullable, ...", "void", "printf=1/2 exits"},
    {"errx", "int, R str nullable, ...", "void", "printf=1/2 exits"},
    {"verr", "int, R str nullable, other", "void", "printf=1/2 exits"},
    {"verrx", "int, R str nullable, other", "void", "printf=1/2 exits"},
    {"warn", "R str nullable, ...", "void", "printf=0/1"},
    {"warnx", "R str nullable, ...", "void", "printf=0/1"},
    {"vwarn", "R str nullable, other", "void", "printf=0/1"},
    {"vwarnx", "R str nullable, other", "void", "printf=0/1"},
    {"error", "int, int, R str, ...", "void", "printf=2/3"},
    {"error_at_line", "int, int, R str nullable, int, R str, ...", "void",
     "printf=4/5"},
    {"openlog", "R str nullable kept, int, int", "void", ""},
    {"syslog", "int, R str, ...", "void",
     "printf=1/2 chk=__syslog_chk:0/_/1/2"},
    {"vsyslog", "int, R str, other", "void",
     "printf=1/2 chk=__vsyslog_chk:0/_/1/2"},
    {"uname", "W", "int", "wrapper=uname"},
    {"getrlimit", "int, W", "int", ""},
    {"setrlimit", "int, R", "int", ""},
    {"getrusage", "int, W", "int", ""},
    {"tcgetattr", "int, W", "int", ""},
    {"tcsetattr", "int, int, R", "int", ""},
    {"cfmakeraw", "W", "void", ""},
    {"cfgetispeed", "R", "int", ""},
    {"cfgetospeed", "R", "int", ""},
    {"cfsetispeed", "W, int", "int", ""},
    {"cfsetospeed", "W, int", "int", ""},
});

// <pthread.h>, <threads.h> (§5.3: thread starts and destructors are entry
// points; once-routines run synchronously).
static constexpr auto ThreadExpectations = std::to_array<Expectation>({
    {"pthread_create", "W, R nullable, fn, none nullable", "int",
     "spawns=0/2/3"},
    {"pthread_join", "other, W nullable", "int", "joins=0/1"},
    {"pthread_setcancelstate", "int, W nullable", "int", ""},
    {"pthread_setcanceltype", "int, W nullable", "int", ""},
    {"pthread_attr_init", "W", "int", ""},
    {"pthread_attr_destroy", "RW", "int", ""},
    {"pthread_attr_setdetachstate", "RW, int", "int", ""},
    {"pthread_attr_getdetachstate", "R, W", "int", ""},
    {"pthread_attr_setstacksize", "RW, int", "int", ""},
    {"pthread_attr_getstacksize", "R, W", "int", ""},
    {"pthread_attr_setstack", "RW, none, int", "int", ""},
    {"pthread_mutex_init", "W, R nullable", "int", "makeslock=0"},
    {"pthread_mutex_destroy", "RW", "int", "makeslock=0"},
    {"pthread_mutex_lock", "RW", "int", "locks=0"},
    {"pthread_mutex_trylock", "RW", "int", "trylocks=0"},
    {"pthread_mutex_timedlock", "RW, R", "int", "trylocks=0"},
    {"pthread_mutex_unlock", "RW", "int", "unlocks=0"},
    {"pthread_mutexattr_init", "W", "int", ""},
    {"pthread_mutexattr_destroy", "RW", "int", ""},
    {"pthread_mutexattr_settype", "RW, int", "int", ""},
    {"pthread_mutexattr_gettype", "R, W", "int", ""},
    {"pthread_mutexattr_setpshared", "RW, int", "int", ""},
    {"pthread_cond_init", "W, R nullable", "int", ""},
    {"pthread_cond_destroy", "RW", "int", ""},
    {"pthread_cond_wait", "RW, RW", "int", "waits=1"},
    {"pthread_cond_timedwait", "RW, RW, R nullable", "int", "waits=1"},
    {"pthread_cond_signal", "RW", "int", ""},
    {"pthread_cond_broadcast", "RW", "int", ""},
    {"pthread_condattr_init", "W", "int", ""},
    {"pthread_condattr_destroy", "RW", "int", ""},
    {"pthread_condattr_setclock", "RW, int", "int", ""},
    {"pthread_rwlock_init", "W, R nullable", "int", "makeslock=0"},
    {"pthread_rwlock_destroy", "RW", "int", "makeslock=0"},
    {"pthread_rwlock_rdlock", "RW", "int", "locks=0/shared"},
    {"pthread_rwlock_wrlock", "RW", "int", "locks=0"},
    {"pthread_rwlock_tryrdlock", "RW", "int", "trylocks=0/shared"},
    {"pthread_rwlock_trywrlock", "RW", "int", "trylocks=0"},
    {"pthread_rwlock_unlock", "RW", "int", "unlocks=0"},
    {"pthread_spin_init", "W, int", "int", "makeslock=0"},
    {"pthread_spin_destroy", "RW", "int", "makeslock=0"},
    {"pthread_spin_lock", "RW", "int", "locks=0"},
    {"pthread_spin_trylock", "RW", "int", "trylocks=0"},
    {"pthread_spin_unlock", "RW", "int", "unlocks=0"},
    {"pthread_barrier_init", "W, R nullable, int", "int", ""},
    {"pthread_barrier_wait", "RW", "int", ""},
    {"pthread_barrier_destroy", "RW", "int", ""},
    {"pthread_once", "RW, fn", "int", "once=0"},
    {"pthread_key_create", "W, fn", "int", ""},
    {"pthread_sigmask", "int, R nullable, W nullable", "int", ""},
    {"pthread_setname_np", "other, R str", "int", ""},
    {"pthread_setname_np#2", "R str", "int", ""},
    {"pthread_getname_np", "other, W bytes=a2, int", "int", ""},
    {"thrd_create", "W, fn, none nullable", "int", "spawns=0/1/2"},
    {"dispatch_async", "none, none", "void", "spawns"},
    {"dispatch_async_f", "none, none nullable, fn", "void", "spawns"},
    {"dispatch_apply", "int, none, none", "void", "spawns"},
    {"dispatch_apply_f", "int, none, none nullable, fn", "void", "spawns"},
    {"thrd_join", "other, W nullable", "int", "joins=0"},
    {"thrd_sleep", "R, W nullable", "int", ""},
    {"mtx_init", "W, int", "int", "makeslock=0"},
    {"mtx_lock", "RW", "int", "locks=0"},
    {"mtx_trylock", "RW", "int", "trylocks=0"},
    {"mtx_timedlock", "RW, R", "int", "trylocks=0"},
    {"mtx_unlock", "RW", "int", "unlocks=0"},
    {"mtx_destroy", "RW", "void", "makeslock=0"},
    {"cnd_init", "W", "int", ""},
    {"cnd_signal", "RW", "int", ""},
    {"cnd_broadcast", "RW", "int", ""},
    {"cnd_wait", "RW, RW", "int", "waits=1"},
    {"cnd_timedwait", "RW, RW, R", "int", "waits=1"},
    {"cnd_destroy", "RW", "void", ""},
    {"tss_create", "W, fn", "int", ""},
    {"call_once", "RW, fn", "void", "once=0"},
});

// Signals (handlers are entry points), non-local jumps (§5.4), scheduling,
// semaphores, trees and searches (synchronous comparators), walks, spawning
// and polling.
static constexpr auto SignalExpectations = std::to_array<Expectation>({
    {"sigaction", "int, R nullable, W nullable", "int", "handler"},
    {"signal", "int, none nullable", "ptr", "handler"},
    {"bsd_signal", "int, none nullable", "ptr", "handler"},
    {"sigset", "int, none nullable", "ptr", "handler"},
    {"sigvec", "int, R nullable, W nullable", "int", "handler"},
    {"sigemptyset", "W", "int", ""},
    {"sigfillset", "W", "int", ""},
    {"sigaddset", "RW, int", "int", ""},
    {"sigdelset", "RW, int", "int", ""},
    {"sigismember", "R, int", "int", ""},
    {"sigprocmask", "int, R nullable, W nullable", "int", ""},
    {"sigsuspend", "R", "int", ""},
    {"sigwait", "R, W", "int", ""},
    {"sigwaitinfo", "R, W nullable", "int", ""},
    {"sigtimedwait", "R, W nullable, R nullable", "int", ""},
    {"sigpending", "W", "int", ""},
    {"sigaltstack", "R nullable, W nullable", "int", ""},
    {"psignal", "int, R str nullable", "void", ""},
    {"psiginfo", "R, R str nullable", "void", ""},
    {"wait", "W nullable", "int", ""},
    {"waitpid", "int, W nullable, int", "int", ""},
    {"waitid", "int, int, W nullable, int", "int", ""},
    {"wait4", "int, W nullable, int, W nullable", "int", ""},
    {"sched_getaffinity", "int, int, W bytes=a1", "int", ""},
    {"sched_setaffinity", "int, int, R bytes=a1", "int", ""},
    {"sched_getparam", "int, W nullable", "int", ""},
    {"sched_setparam", "int, R nullable", "int", ""},
    {"sched_setscheduler", "int, int, R nullable", "int", ""},
    {"sem_open", "R str, int, ...", "ptr", ""},
    {"sem_unlink", "R str", "int", ""},
    {"sem_init", "W, int, int", "int", ""},
    {"sem_timedwait", "none, R", "int", ""},
    {"sem_getvalue", "none, W", "int", ""},
    {"tsearch", "none nullable kept, RW nullable, fn", "ptr", ""},
    {"tfind", "none nullable, R nullable, fn", "ptr", ""},
    {"tdelete", "none nullable, RW nullable, fn", "ptr", ""},
    {"lfind", "none nullable, R nullable, RW, int, fn", "ptr of=a1", ""},
    {"lsearch", "none nullable, RW, RW, int, fn", "ptr of=a1", ""},
    {"ftw", "R str, fn, int", "int", ""},
    {"nftw", "R str, fn, int, int", "int", ""},
    {"posix_spawn",
     "W nullable, R str, R nullable, R nullable, R nullable, R nullable", "int",
     ""},
    {"posix_spawnp",
     "W nullable, R str, R nullable, R nullable, R nullable, R nullable", "int",
     ""},
    {"poll", "RW bytes=a1*8 nullable-if=a1, int, int", "int",
     "chk=__poll_chk:0/1/2/size"},
    {"ppoll", "RW bytes=a1*8 nullable-if=a1, int, R nullable, R nullable",
     "int", "chk=__ppoll_chk:0/1/2/3/size"},
    {"select",
     "int, RW bytes=(a0+7)/8 nullable, RW bytes=(a0+7)/8 nullable, RW "
     "bytes=(a0+7)/8 nullable, RW nullable",
     "int", ""},
    {"pselect",
     "int, RW bytes=(a0+7)/8 nullable, RW bytes=(a0+7)/8 nullable, RW "
     "bytes=(a0+7)/8 nullable, R nullable, R nullable",
     "int", ""},
    {"epoll_ctl", "int, int, int, R nullable", "int", ""},
    {"epoll_wait", "int, W bytes=a2*12 nullable-if=a2, int, int", "int", ""},
    {"epoll_pwait", "int, W bytes=a2*12 nullable-if=a2, int, int, R nullable",
     "int", ""},
    {"kevent",
     "int, R bytes=a2*32 nullable-if=a2, int, W bytes=a4*32 nullable-if=a4, "
     "int, R nullable",
     "int", ""},
});

// Sockets, name resolution, interfaces and the remaining system interfaces.
static constexpr auto NetworkExpectations = std::to_array<Expectation>({
    {"socketpair", "int, int, int, W bytes=8", "int", ""},
    {"bind", "int, R bytes=a2 nullable-if=a2, int", "int", ""},
    {"connect", "int, R bytes=a2 nullable-if=a2, int", "int", ""},
    {"accept", "int, W nullable, RW nullable", "int", "wrapper=accept"},
    {"accept4", "int, W bytes=*a2 nullable, RW bytes=4 nullable, int", "int",
     ""},
    {"send", "int, R bytes=a2 nullable-if=a2, int, int", "int", ""},
    {"sendto",
     "int, R bytes=a2 nullable-if=a2, int, int, R bytes=a5 nullable, int",
     "int", ""},
    {"sendmsg", "int, R, int", "int", "wrapper=sendmsg"},
    {"recv", "int, W bytes=a2 nullable-if=a2, int, int", "int",
     "chk=__recv_chk:0/1/2/size/3"},
    {"recvfrom",
     "int, W bytes=a2 nullable-if=a2, int, int, W nullable, RW nullable", "int",
     "wrapper=recvfrom chk=__recvfrom_chk:0/1/2/size/3/4/5"},
    {"recvmsg", "int, RW, int", "int", "wrapper=recvmsg"},
    {"getsockopt", "int, int, int, W nullable, RW", "int",
     "wrapper=getsockopt"},
    {"setsockopt", "int, int, int, R bytes=a4 nullable, int", "int", ""},
    {"getsockname", "int, W, RW", "int", "wrapper=getsockname"},
    {"getpeername", "int, W, RW", "int", "wrapper=getpeername"},
    {"getaddrinfo",
     "R str nullable, R str nullable, R nullable, W bytes=8 owner== "
     "0/freeaddrinfo",
     "int", ""},
    {"getnameinfo",
     "R bytes=a1 nullable, int, W bytes=a3 nullable, int, W bytes=a5 nullable, "
     "int, int",
     "int", ""},
    {"gethostbyname", "R str", "ptr", "unshared=getaddrinfo"},
    {"gethostbyname2", "R str, int", "ptr", "unshared=getaddrinfo"},
    {"gethostbyaddr", "R bytes=a1, int, int", "ptr", "unshared=getnameinfo"},
    {"getservbyname", "R str, R str nullable", "ptr", "unshared=getaddrinfo"},
    {"getservbyport", "int, R str nullable", "ptr", ""},
    {"getprotobyname", "R str", "ptr", ""},
    {"herror", "R str nullable", "void", ""},
    {"inet_ntop", "int, R, W bytes=a3, int", "ptr of=a2", "wrapper=inet_ntop"},
    {"inet_pton", "int, R str, W", "int", "wrapper=inet_pton"},
    {"inet_addr", "R str", "int", ""},
    {"inet_aton", "R str, W nullable", "int", ""},
    {"inet_network", "R str", "int", ""},
    {"getifaddrs", "W bytes=8 owner== 0/freeifaddrs", "int", ""},
    {"if_nametoindex", "R str", "int", ""},
    {"if_indextoname", "int, W", "ptr of=a1", "wrapper=if_indextoname"},
    {"readv", "int, R bytes=a2*16 nullable-if=a2, int", "int", "wrapper=readv"},
    {"writev", "int, R bytes=a2*16 nullable-if=a2, int", "int",
     "wrapper=writev"},
    {"preadv", "int, R bytes=a2*16 nullable-if=a2, int, int", "int",
     "wrapper=preadv"},
    {"pwritev", "int, R bytes=a2*16 nullable-if=a2, int, int", "int",
     "wrapper=pwritev"},
    {"sendfile", "int, int, RW nullable, int", "int", ""},
    {"getrandom", "W bytes=a1 nullable-if=a1, int, int", "int", ""},
    {"inotify_add_watch", "int, R str, int", "int", ""},
    {"timerfd_settime", "int, int, R, W nullable", "int", ""},
    {"timerfd_gettime", "int, W", "int", ""},
    {"signalfd", "int, R, int", "int", ""},
    {"sysinfo", "W", "int", ""},
    {"sysctlbyname", "R str, W nullable, RW nullable, R nullable, int", "int",
     "wrapper=sysctlbyname"},
    {"sysctl", "R, int, W nullable, RW nullable, R nullable, int", "int",
     "wrapper=sysctl"},
    {"basename_r", "R str nullable, W", "ptr of=a1", "wrapper=basename_r"},
    {"dirname_r", "R str nullable, W", "ptr of=a1", "wrapper=dirname_r"},
    {"sprintf_l", "W, none nullable, R str, ...", "int",
     "printf=2/3 wrapper=sprintf_l"},
    {"snprintf_l", "W bytes=a1 nullable-if=a1, int, none nullable, R str, ...",
     "int", "printf=3/4 wrapper=snprintf_l"},
    {"vsnprintf_l",
     "W bytes=a1 nullable-if=a1, int, none nullable, R str, other", "int",
     "printf=3/4 wrapper=vsnprintf_l"},
    {"shmctl", "int, int, RW nullable", "int", ""},
    {"mq_open", "R str, int, ...", "int", ""},
    {"mq_unlink", "R str", "int", ""},
    {"mq_send", "int, R bytes=a2 nullable-if=a2, int, int", "int", ""},
    {"mq_receive", "int, W bytes=a2, int, W nullable", "int", ""},
    {"aio_read", "RW kept", "int", ""},
    {"aio_write", "RW kept", "int", ""},
    {"aio_error", "R", "int", ""},
    {"aio_return", "RW", "int", ""},
    {"aio_suspend", "R bytes=a1*8, int, R nullable", "int", ""},
    {"aio_cancel", "int, RW nullable", "int", ""},
    {"setmntent", "R str, R str", "ptr owned=endmntent", ""},
    {"getmntent", "RW", "ptr", ""},
    {"endmntent", "handle releases", "int", ""},
    {"fts_open", "R, int, fn", "ptr owned=fts_close", ""},
    {"fts_read", "RW", "ptr", ""},
    {"fts_children", "RW, int", "ptr", ""},
    {"fts_set", "RW, RW, int", "int", ""},
    {"fts_close", "handle releases", "int", ""},
});

// <wchar.h>, <wctype.h>, <uchar.h>: wide lengths count wchar_t elements;
// multibyte buffers count bytes.
static constexpr auto WideExpectations = std::to_array<Expectation>({
    {"wcslen", "R str", "int value=strlen(a0)", "wide"},
    {"wcsnlen", "R count=min(a1,strlen(a0)+1) nullable-if=a1, int",
     "int value=min(a1,strlen(a0))", "wide"},
    {"wcscpy", "W count=strlen(a1)+1, R str", "ptr is=a0",
     "wide chk=__wcscpy_chk:0/1/size"},
    {"wcsncpy",
     "W count=a2 nullable-if=a2, R count=min(a2,strlen(a1)+1) nullable-if=a2, "
     "int",
     "ptr is=a0", "wide chk=__wcsncpy_chk:0/1/2/size"},
    {"wcpcpy", "W count=strlen(a1)+1, R str", "ptr of=a0",
     "wide chk=__wcpcpy_chk:0/1/size"},
    {"wcpncpy",
     "W count=a2 nullable-if=a2, R count=min(a2,strlen(a1)+1) nullable-if=a2, "
     "int",
     "ptr of=a0", "wide chk=__wcpncpy_chk:0/1/2/size"},
    {"wcscat", "RW str count=strlen(a0)+strlen(a1)+1, R str", "ptr is=a0",
     "wide chk=__wcscat_chk:0/1/size"},
    {"wcsncat",
     "RW str count=strlen(a0)+min(a2,strlen(a1))+1, R "
     "count=min(a2,strlen(a1)+1) nullable-if=a2, int",
     "ptr is=a0", "wide chk=__wcsncat_chk:0/1/2/size"},
    {"wcscmp", "R str, R str", "int", "wide"},
    {"wcsncmp",
     "R count=min(a2,strlen(a0)+1) nullable-if=a2, R "
     "count=min(a2,strlen(a1)+1) nullable-if=a2, int",
     "int", "wide"},
    {"wcscasecmp", "R str, R str", "int", "wide"},
    {"wcsncasecmp",
     "R count=min(a2,strlen(a0)+1) nullable-if=a2, R "
     "count=min(a2,strlen(a1)+1) nullable-if=a2, int",
     "int", "wide"},
    {"wcscoll", "R str, R str", "int", "wide"},
    {"wcsxfrm", "W count=a2 nullable-if=a2, R str, int", "int", "wide"},
    {"wcschr", "R str scan=1, int", "ptr of=a0", "wide"},
    {"wcsrchr", "R str, int", "ptr of=a0", "wide"},
    {"wcsstr", "R scan=strlen(a1), R str", "ptr of=a0", "wide"},
    {"wcspbrk", "R scan=1, R str", "ptr of=a0", "wide"},
    {"wcsspn", "R scan=1, R str", "int", "wide"},
    {"wcscspn", "R scan=1, R str", "int", "wide"},
    {"wcstok", "RW str nullable, R str, RW bytes=8 into=a0", "ptr of=a0",
     "wide"},
    {"wcswidth", "R count=min(a1,strlen(a0)+1) nullable-if=a1, int", "int",
     "wide"},
    {"wmemcpy", "W count=a2 nullable-if=a2, R count=a2 nullable-if=a2, int",
     "ptr is=a0", "wide chk=__wmemcpy_chk:0/1/2/size"},
    {"wmemmove", "W count=a2 nullable-if=a2, R count=a2 nullable-if=a2, int",
     "ptr is=a0", "wide chk=__wmemmove_chk:0/1/2/size"},
    {"wmemset", "W count=a2 nullable-if=a2, int, int", "ptr is=a0",
     "wide chk=__wmemset_chk:0/1/2/size"},
    {"wmemcmp", "R count=a2 nullable-if=a2, R count=a2 nullable-if=a2, int",
     "int", "wide"},
    {"wmemchr", "R scan=1 count=a2 nullable-if=a2, int, int", "ptr of=a0",
     "wide"},
    {"wmempcpy", "W count=a2 nullable-if=a2, R count=a2 nullable-if=a2, int",
     "ptr of=a0", "wide chk=__wmempcpy_chk:0/1/2/size"},
    {"wcstol", "R str, W bytes=8 nullable into=a0, int", "int",
     "wide chk=__isoc23_wcstol:0/1/2"},
    {"wcstoll", "R str, W bytes=8 nullable into=a0, int", "int",
     "wide chk=__isoc23_wcstoll:0/1/2"},
    {"wcstoul", "R str, W bytes=8 nullable into=a0, int", "int",
     "wide chk=__isoc23_wcstoul:0/1/2"},
    {"wcstoull", "R str, W bytes=8 nullable into=a0, int", "int",
     "wide chk=__isoc23_wcstoull:0/1/2"},
    {"wcstod", "R str, W bytes=8 nullable into=a0", "int", "wide"},
    {"wcstof", "R str, W bytes=8 nullable into=a0", "int", "wide"},
    {"wcstold", "R str, W bytes=8 nullable into=a0", "int", "wide"},
    {"mbsinit", "R nullable", "int", "wide"},
    {"mbrlen", "R bytes=min(a1,strlen(a0)+1) nullable, int, RW nullable", "int",
     "chk=__mbrlen:0/1/2"},
    {"mbrtowc",
     "W nullable, R bytes=min(a2,strlen(a1)+1) nullable, int, RW nullable",
     "int", ""},
    {"wcrtomb", "W nullable, int, RW nullable", "int",
     "wide chk=__wcrtomb_chk:0/1/2/size"},
    {"mbsrtowcs", "W count=a2 nullable, RW, int, RW nullable", "int",
     "wide chk=__mbsrtowcs_chk:0/1/2/3/size"},
    {"wcsrtombs", "W bytes=a2 nullable, RW, int, RW nullable", "int",
     "wide chk=__wcsrtombs_chk:0/1/2/3/size"},
    {"mbsnrtowcs", "W count=a3 nullable, RW, int, int, RW nullable", "int",
     "wide chk=__mbsnrtowcs_chk:0/1/2/3/4/size"},
    {"wcsnrtombs", "W bytes=a3 nullable, RW, int, int, RW nullable", "int",
     "wide chk=__wcsnrtombs_chk:0/1/2/3/4/size"},
    {"fgetwc", "RW", "int", "wide"},
    {"getwc", "RW", "int", "wide"},
    {"fputwc", "int, RW", "int", "wide"},
    {"putwc", "int, RW", "int", "wide"},
    {"ungetwc", "int, RW", "int", "wide"},
    {"fgetws", "W count=a1 nullable-if=a1, int, RW", "ptr of=a0",
     "wide chk=__fgetws_chk:0/size/1/2"},
    {"fputws", "R str, RW", "int", "wide"},
    {"fwide", "RW, int", "int", "wide"},
    {"wprintf", "R str, ...", "int", "wide printf=0/1 chk=__wprintf_chk:_/0/1"},
    {"fwprintf", "RW, R str, ...", "int",
     "wide printf=1/2 chk=__fwprintf_chk:0/_/1/2"},
    {"swprintf", "W count=a1 nullable-if=a1, int, R str, ...", "int",
     "wide printf=2/3 chk=__swprintf_chk:0/1/_/size/2/3"},
    {"vwprintf", "R str, other", "int",
     "wide printf=0/1 chk=__vwprintf_chk:_/0/1"},
    {"vfwprintf", "RW, R str, other", "int",
     "wide printf=1/2 chk=__vfwprintf_chk:0/_/1/2"},
    {"vswprintf", "W count=a1 nullable-if=a1, int, R str, other", "int",
     "wide printf=2/3 chk=__vswprintf_chk:0/1/_/size/2/3"},
    {"wscanf", "R str, ...", "int",
     "wide scanf=0/1 chk=__isoc99_wscanf:0/1 chk=__isoc23_wscanf:0/1"},
    {"fwscanf", "RW, R str, ...", "int",
     "wide scanf=1/2 chk=__isoc99_fwscanf:0/1/2 chk=__isoc23_fwscanf:0/1/2"},
    {"swscanf", "R str, R str, ...", "int",
     "wide scanf=1/2 chk=__isoc99_swscanf:0/1/2 chk=__isoc23_swscanf:0/1/2"},
    {"vwscanf", "R str, other", "int",
     "wide scanf=0/1 chk=__isoc99_vwscanf:0/1 chk=__isoc23_vwscanf:0/1"},
    {"vfwscanf", "RW, R str, other", "int",
     "wide scanf=1/2 chk=__isoc99_vfwscanf:0/1/2 chk=__isoc23_vfwscanf:0/1/2"},
    {"vswscanf", "R str, R str, other", "int",
     "wide scanf=1/2 chk=__isoc99_vswscanf:0/1/2 chk=__isoc23_vswscanf:0/1/2"},
    {"wcsftime", "W count=a1 nullable-if=a1, int, R str, R", "int", "wide"},
    {"open_wmemstream", "W bytes=8 owner!= 0/free, W",
     "ptr owned=fclose over=a0", "wide"},
    {"wctype", "R str", "int", ""},
    {"wctrans", "R str", "int", ""},
    {"mbrtoc8",
     "W nullable, R bytes=min(a2,strlen(a1)+1) nullable, int, RW nullable",
     "int", ""},
    {"mbrtoc16",
     "W nullable, R bytes=min(a2,strlen(a1)+1) nullable, int, RW nullable",
     "int", ""},
    {"mbrtoc32",
     "W nullable, R bytes=min(a2,strlen(a1)+1) nullable, int, RW nullable",
     "int", ""},
    {"c8rtomb", "W nullable, int, RW nullable", "int", ""},
    {"c16rtomb", "W nullable, int, RW nullable", "int", ""},
    {"c32rtomb", "W nullable, int, RW nullable", "int", ""},
});

// <math.h>, <errno.h>, <ctype.h>.
static constexpr auto MathExpectations = std::to_array<Expectation>({
    {"frexp", "other, W", "int", "chk=__frexp:0/1"},
    {"frexpf", "other, W", "int", "chk=__frexpf:0/1"},
    {"frexpl", "other, W", "int", "chk=__frexpl:0/1"},
    {"modf", "other, W", "int", "chk=__modf:0/1"},
    {"modff", "other, W", "int", "chk=__modff:0/1"},
    {"modfl", "other, W", "int", "chk=__modfl:0/1"},
    {"remquo", "other, other, W", "int", "chk=__remquo:0/1/2"},
    {"remquof", "other, other, W", "int", "chk=__remquof:0/1/2"},
    {"remquol", "other, other, W", "int", "chk=__remquol:0/1/2"},
    {"nan", "R str", "int", "chk=__nan:0"},
    {"nanf", "R str", "int", "chk=__nanf:0"},
    {"nanl", "R str", "int", "chk=__nanl:0"},
    {"sincos", "other, W, W", "void", ""},
    {"sincosf", "other, W, W", "void", ""},
    {"sincosl", "other, W, W", "void", ""},
    {"lgamma_r", "other, W", "int", ""},
});

// Compiler builtins (Clang's Builtins.td) and the assertion-failure entry
// points of glibc, musl and macOS. Each __sync builtin also has the sized
// forms Sema resolves it to.
static constexpr auto BuiltinExpectations = std::to_array<Expectation>({
    {"__atomic_load", "int, R bytes=a0, W bytes=a0, int", "void", ""},
    {"__atomic_store", "int, W bytes=a0, R bytes=a0, int", "void", ""},
    {"__atomic_exchange", "int, RW bytes=a0, R bytes=a0, W bytes=a0, int",
     "void", ""},
    {"__atomic_compare_exchange",
     "int, RW bytes=a0, RW bytes=a0, R bytes=a0, int, int", "int", ""},
    {"__assert_fail", "R str, R str, int, R str nullable", "void", "exits"},
    {"__assert_perror_fail", "int, R str, int, R str nullable", "void",
     "exits"},
    {"__assert_rtn", "R str nullable, R str, int, R str", "void", "exits"},
    {"__assert", "R str, R str, int", "void", "exits"},
});

// RFC 0039 §3: the calls that end the process or unwind the stack.
static constexpr auto ExitExpectations = std::to_array<Expectation>({
    {"abort", "", "void", "exits"},
    {"exit", "int", "void", "exits"},
    {"_exit", "int", "void", "exits"},
    {"_Exit", "int", "void", "exits"},
    {"quick_exit", "int", "void", "exits"},
    {"__stack_chk_fail", "", "void", "exits"},
    {"__chk_fail", "", "void", "exits"},
    {"__fortify_fail", "R str", "void", "exits"},
    {"_ZSt9terminatev", "", "void", "exits"},
    {"__dynamic_cast", "R bytes=8, none, none, int", "ptr", ""},
    {"__cxa_throw", "none, none, fn", "void", "unwinds"},
    {"__cxa_rethrow", "", "void", "unwinds"},
    {"_Unwind_RaiseException", "none", "int", "unwinds"},
    {"_Unwind_Resume", "none", "void", "unwinds"},
    {"_Unwind_Resume_or_Rethrow", "none", "int", "unwinds"},
    {"_ZSt17rethrow_exceptionSt13exception_ptr", "none", "void", "unwinds"},
    {"_ZSt17rethrow_exceptionNSt15__exception_ptr13exception_ptrE", "none",
     "void", "unwinds"},
    {"_ZSt17__throw_bad_allocv", "", "void", "unwinds"},
    {"_ZSt16__throw_bad_castv", "", "void", "unwinds"},
    {"_ZSt18__throw_bad_typeidv", "", "void", "unwinds"},
    {"_ZSt21__throw_bad_exceptionv", "", "void", "unwinds"},
    {"_ZSt25__throw_bad_function_callv", "", "void", "unwinds"},
    {"_ZSt28__throw_bad_array_new_lengthv", "", "void", "unwinds"},
    {"_ZSt19__throw_logic_errorPKc", "R str", "void", "unwinds"},
    {"_ZSt20__throw_domain_errorPKc", "R str", "void", "unwinds"},
    {"_ZSt24__throw_invalid_argumentPKc", "R str", "void", "unwinds"},
    {"_ZSt20__throw_length_errorPKc", "R str", "void", "unwinds"},
    {"_ZSt20__throw_out_of_rangePKc", "R str", "void", "unwinds"},
    {"_ZSt24__throw_out_of_range_fmtPKcz", "R str, ...", "void", "unwinds"},
    {"_ZSt21__throw_runtime_errorPKc", "R str", "void", "unwinds"},
    {"_ZSt19__throw_range_errorPKc", "R str", "void", "unwinds"},
    {"_ZSt22__throw_overflow_errorPKc", "R str", "void", "unwinds"},
    {"_ZSt23__throw_underflow_errorPKc", "R str", "void", "unwinds"},
    {"_ZSt20__throw_system_errori", "int", "void", "unwinds"},
    {"_ZSt19__throw_future_errori", "int", "void", "unwinds"},
    {"_ZSt19__throw_ios_failurePKc", "R str", "void", "unwinds"},
    {"_ZSt19__throw_ios_failurePKci", "R str, int", "void", "unwinds"},
});

// RFC 0039 §6 and §7: the C++ libraries' failed checks, and the members of
// their shared objects that take a raw buffer (the implicit object first).
// clang-format off
static constexpr auto CxxExpectations = std::to_array<Expectation>({
    {"_ZSt21__glibcxx_assert_failPKciS0_S0_", "none, int, none, none", "void",
     "wrapper=glibcxx_assert_fail"},
    {"_ZNSt3__122__libcpp_verbose_abortEPKcz", "none, ...", "void",
     "wrapper=libcpp_verbose_abort"},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm", "RW bytes=24, R bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKc", "RW bytes=24, R str", "ptr", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKcm", "RW bytes=24, R bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKc", "RW bytes=24, R str", "ptr", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKcm", "RW bytes=24, int, R bytes=a3 nullable-if=a3, int", "ptr", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKc", "RW bytes=24, int, R str", "ptr", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7replaceEmmPKcm", "RW bytes=24, int, int, R bytes=a4 nullable-if=a4, int", "ptr", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7replaceEmmPKc", "RW bytes=24, int, int, R str", "ptr", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE4findEPKcmm", "R bytes=24, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE5rfindEPKcmm", "R bytes=24, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE13find_first_ofEPKcmm", "R bytes=24, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE12find_last_ofEPKcmm", "R bytes=24, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE17find_first_not_ofEPKcmm", "R bytes=24, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE16find_last_not_ofEPKcmm", "R bytes=24, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7compareEPKc", "R bytes=24, R str", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7compareEmmPKc", "R bytes=24, int, int, R str", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7compareEmmPKcm", "R bytes=24, int, int, R bytes=a4 nullable-if=a4, int", "int", ""},
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE4copyEPcmm", "R bytes=24, W nullable-if=a2, int, int", "int", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6__initEPKcm", "RW bytes=24, R bytes=a2 nullable-if=a2, int", "void", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6__initEPKcmm", "RW bytes=24, R bytes=a2 nullable-if=a2, int, int", "void", ""},
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE21__grow_by_and_replaceEmmmmmmPKc", "RW bytes=24, int, int, int, int, int, int, R bytes=a6 nullable-if=a6", "void", ""},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE6appendEPKwm", "RW bytes=24, R count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE6appendEPKw", "RW bytes=24, R str", "ptr", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE6assignEPKwm", "RW bytes=24, R count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE6assignEPKw", "RW bytes=24, R str", "ptr", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE6insertEmPKwm", "RW bytes=24, int, R count=a3 nullable-if=a3, int", "ptr", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE6insertEmPKw", "RW bytes=24, int, R str", "ptr", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE7replaceEmmPKwm", "RW bytes=24, int, int, R count=a4 nullable-if=a4, int", "ptr", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE7replaceEmmPKw", "RW bytes=24, int, int, R str", "ptr", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE4findEPKwmm", "R bytes=24, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE5rfindEPKwmm", "R bytes=24, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE13find_first_ofEPKwmm", "R bytes=24, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE12find_last_ofEPKwmm", "R bytes=24, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE17find_first_not_ofEPKwmm", "R bytes=24, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE16find_last_not_ofEPKwmm", "R bytes=24, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE7compareEPKw", "R bytes=24, R str", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE7compareEmmPKw", "R bytes=24, int, int, R str", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE7compareEmmPKwm", "R bytes=24, int, int, R count=a4 nullable-if=a4, int", "int", "wide"},
    {"_ZNKSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE4copyEPwmm", "R bytes=24, W nullable-if=a2, int, int", "int", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE6__initEPKwm", "RW bytes=24, R count=a2 nullable-if=a2, int", "void", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE6__initEPKwmm", "RW bytes=24, R count=a2 nullable-if=a2, int, int", "void", "wide"},
    {"_ZNSt3__112basic_stringIwNS_11char_traitsIwEENS_9allocatorIwEEE21__grow_by_and_replaceEmmmmmmPKw", "RW bytes=24, int, int, int, int, int, int, R count=a6 nullable-if=a6", "void", "wide"},
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE5writeEPKcl", "RW, R bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt3__113basic_istreamIcNS_11char_traitsIcEEE4readEPcl", "RW, W bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt3__113basic_istreamIcNS_11char_traitsIcEEE8readsomeEPcl", "RW, W bytes=a2 nullable-if=a2, int", "int", ""},
    {"_ZNSt3__113basic_istreamIcNS_11char_traitsIcEEE3getEPcl", "RW, W bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt3__113basic_istreamIcNS_11char_traitsIcEEE3getEPclc", "RW, W bytes=a2 nullable-if=a2, int, int", "ptr", ""},
    {"_ZNSt3__113basic_istreamIcNS_11char_traitsIcEEE7getlineEPcl", "RW, W bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt3__113basic_istreamIcNS_11char_traitsIcEEE7getlineEPclc", "RW, W bytes=a2 nullable-if=a2, int, int", "ptr", ""},
    {"_ZNSt3__113basic_ostreamIwNS_11char_traitsIwEEE5writeEPKwl", "RW, R count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt3__113basic_istreamIwNS_11char_traitsIwEEE4readEPwl", "RW, W count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt3__113basic_istreamIwNS_11char_traitsIwEEE8readsomeEPwl", "RW, W count=a2 nullable-if=a2, int", "int", "wide"},
    {"_ZNSt3__113basic_istreamIwNS_11char_traitsIwEEE3getEPwl", "RW, W count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt3__113basic_istreamIwNS_11char_traitsIwEEE3getEPwlw", "RW, W count=a2 nullable-if=a2, int, int", "ptr", "wide"},
    {"_ZNSt3__113basic_istreamIwNS_11char_traitsIwEEE7getlineEPwl", "RW, W count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt3__113basic_istreamIwNS_11char_traitsIwEEE7getlineEPwlw", "RW, W count=a2 nullable-if=a2, int, int", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE6appendEPKcm", "RW bytes=32, R bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE6appendEPKc", "RW bytes=32, R str", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE6assignEPKcm", "RW bytes=32, R bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE6assignEPKc", "RW bytes=32, R str", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE6insertEmPKcm", "RW bytes=32, int, R bytes=a3 nullable-if=a3, int", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE6insertEmPKc", "RW bytes=32, int, R str", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE7replaceEmmPKcm", "RW bytes=32, int, int, R bytes=a4 nullable-if=a4, int", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE7replaceEmmPKc", "RW bytes=32, int, int, R str", "ptr", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE4findEPKcmm", "R bytes=32, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE5rfindEPKcmm", "R bytes=32, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE13find_first_ofEPKcmm", "R bytes=32, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE12find_last_ofEPKcmm", "R bytes=32, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE17find_first_not_ofEPKcmm", "R bytes=32, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE16find_last_not_ofEPKcmm", "R bytes=32, R bytes=a3 nullable-if=a3, int, int", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE7compareEPKc", "R bytes=32, R str", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE7compareEmmPKc", "R bytes=32, int, int, R str", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE7compareEmmPKcm", "R bytes=32, int, int, R bytes=a4 nullable-if=a4, int", "int", ""},
    {"_ZNKSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE4copyEPcmm", "R bytes=32, W nullable-if=a2, int, int", "int", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE9_M_appendEPKcm", "RW bytes=32, R bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEE10_M_replaceEmmPKcm", "RW bytes=32, int, int, R bytes=a4 nullable-if=a4, int", "ptr", ""},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE6appendEPKwm", "RW bytes=32, R count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE6appendEPKw", "RW bytes=32, R str", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE6assignEPKwm", "RW bytes=32, R count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE6assignEPKw", "RW bytes=32, R str", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE6insertEmPKwm", "RW bytes=32, int, R count=a3 nullable-if=a3, int", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE6insertEmPKw", "RW bytes=32, int, R str", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE7replaceEmmPKwm", "RW bytes=32, int, int, R count=a4 nullable-if=a4, int", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE7replaceEmmPKw", "RW bytes=32, int, int, R str", "ptr", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE4findEPKwmm", "R bytes=32, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE5rfindEPKwmm", "R bytes=32, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE13find_first_ofEPKwmm", "R bytes=32, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE12find_last_ofEPKwmm", "R bytes=32, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE17find_first_not_ofEPKwmm", "R bytes=32, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE16find_last_not_ofEPKwmm", "R bytes=32, R count=a3 nullable-if=a3, int, int", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE7compareEPKw", "R bytes=32, R str", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE7compareEmmPKw", "R bytes=32, int, int, R str", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE7compareEmmPKwm", "R bytes=32, int, int, R count=a4 nullable-if=a4, int", "int", "wide"},
    {"_ZNKSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE4copyEPwmm", "R bytes=32, W nullable-if=a2, int, int", "int", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE9_M_appendEPKwm", "RW bytes=32, R count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt7__cxx1112basic_stringIwSt11char_traitsIwESaIwEE10_M_replaceEmmPKwm", "RW bytes=32, int, int, R count=a4 nullable-if=a4, int", "ptr", "wide"},
    {"_ZNSo5writeEPKcl", "RW, R bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSi4readEPcl", "RW, W bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSi8readsomeEPcl", "RW, W bytes=a2 nullable-if=a2, int", "int", ""},
    {"_ZNSi3getEPcl", "RW, W bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSi3getEPclc", "RW, W bytes=a2 nullable-if=a2, int, int", "ptr", ""},
    {"_ZNSi7getlineEPcl", "RW, W bytes=a2 nullable-if=a2, int", "ptr", ""},
    {"_ZNSi7getlineEPclc", "RW, W bytes=a2 nullable-if=a2, int, int", "ptr", ""},
    {"_ZNSt13basic_ostreamIwSt11char_traitsIwEE5writeEPKwl", "RW, R count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt13basic_istreamIwSt11char_traitsIwEE4readEPwl", "RW, W count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt13basic_istreamIwSt11char_traitsIwEE8readsomeEPwl", "RW, W count=a2 nullable-if=a2, int", "int", "wide"},
    {"_ZNSt13basic_istreamIwSt11char_traitsIwEE3getEPwl", "RW, W count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt13basic_istreamIwSt11char_traitsIwEE3getEPwlw", "RW, W count=a2 nullable-if=a2, int, int", "ptr", "wide"},
    {"_ZNSt13basic_istreamIwSt11char_traitsIwEE7getlineEPwl", "RW, W count=a2 nullable-if=a2, int", "ptr", "wide"},
    {"_ZNSt13basic_istreamIwSt11char_traitsIwEE7getlineEPwlw", "RW, W count=a2 nullable-if=a2, int, int", "ptr", "wide"},
});
// clang-format on

// RFC 0057 §4.3: the functions no guard needed a row for.
// clang-format off
static constexpr auto ContractExpectations = std::to_array<Expectation>({
    {"fclose", "handle releases", "int", ""},
    {"pclose", "handle releases", "int", ""},
    {"tmpfile", "", "ptr owned=fclose", ""},
    {"__srget", "handle", "int", ""},
    {"__swbuf", "int, handle", "int", ""},
    {"__svfscanf", "handle, R str, other", "int", "scanf=1/2"},
    {"__uflow", "handle", "int", ""},
    {"__overflow", "handle, int", "int", ""},
    {"atexit", "fn", "int", ""},
    {"at_quick_exit", "fn", "int", ""},
    {"ecvt", "other, int, W bytes=4, W bytes=4", "ptr str", "unshared=std::to_chars"},
    {"fcvt", "other, int, W bytes=4, W bytes=4", "ptr str", "unshared=std::to_chars"},
    {"l64a", "int", "ptr str", "unshared=std::to_chars"},
    {"ptsname", "int", "ptr str", "unshared=ptsname_r"},
    {"setkey", "R bytes=64", "void", "unshared"},
    {"encrypt", "RW bytes=64, int", "void", "unshared"},
    {"crypt", "R str, R str", "ptr str", "unshared"},
    {"getlogin", "", "ptr str", "unshared=getlogin_r"},
    {"ttyname", "int", "ptr str", "unshared=ttyname_r"},
    {"strsignal", "int", "ptr str", ""},
    {"strerror_l", "int, handle", "ptr str", ""},
    {"strfromd", "W bytes=a1 nullable-if=a1, int, R str, other", "int", ""},
    {"strfromf", "W bytes=a1 nullable-if=a1, int, R str, other", "int", ""},
    {"strfroml", "W bytes=a1 nullable-if=a1, int, R str, other", "int", ""},
    {"memalign", "int, int", "ptr owned", ""},
    {"pvalloc", "int", "ptr owned", ""},
    {"malloc_usable_size", "handle", "int", ""},
    {"malloc_info", "int, handle", "int", ""},
    {"__error", "", "ptr", ""},
    {"__errno_location", "", "ptr", ""},
    {"__ctype_b_loc", "", "ptr table=256,512", ""},
    {"__ctype_tolower_loc", "", "ptr table=512,1024", ""},
    {"__ctype_toupper_loc", "", "ptr table=512,1024", ""},
    {"setjmp", "W", "int", ""},
    {"_setjmp", "W", "int", ""},
    {"sigsetjmp", "W, int", "int", ""},
    {"__sigsetjmp", "W, int", "int", ""},
    {"longjmp", "R, int", "void", ""},
    {"_longjmp", "R, int", "void", ""},
    {"siglongjmp", "R, int", "void", ""},
    {"fegetenv", "W", "int", ""},
    {"feholdexcept", "W", "int", ""},
    {"fesetenv", "handle", "int", ""},
    {"feupdateenv", "handle", "int", ""},
    {"fegetexceptflag", "W, int", "int", ""},
    {"fesetexceptflag", "R, int", "int", ""},
    {"fetestexceptflag", "R, int", "int", ""},
    {"fegetmode", "W", "int", ""},
    {"fesetmode", "handle", "int", ""},
    {"canonicalize", "W, R", "int", ""},
    {"canonicalizef", "W, R", "int", ""},
    {"canonicalizel", "W, R", "int", ""},
    {"localeconv", "", "ptr", "unshared=std::numpunct"},
    {"duplocale", "handle", "ptr owned=freelocale", ""},
    {"freelocale", "handle releases", "int", ""},
    {"uselocale", "handle", "ptr", ""},
    {"nl_langinfo", "int", "ptr str", ""},
    {"nl_langinfo_l", "int, handle", "ptr str", ""},
    {"catopen", "R str, int", "ptr", ""},
    {"catgets", "handle, int, int, R str", "ptr str", ""},
    {"catclose", "handle", "int", ""},
    {"isalnum_l", "int, handle", "int", ""},
    {"isalpha_l", "int, handle", "int", ""},
    {"isblank_l", "int, handle", "int", ""},
    {"iscntrl_l", "int, handle", "int", ""},
    {"isdigit_l", "int, handle", "int", ""},
    {"isgraph_l", "int, handle", "int", ""},
    {"islower_l", "int, handle", "int", ""},
    {"isprint_l", "int, handle", "int", ""},
    {"ispunct_l", "int, handle", "int", ""},
    {"isspace_l", "int, handle", "int", ""},
    {"isupper_l", "int, handle", "int", ""},
    {"isxdigit_l", "int, handle", "int", ""},
    {"tolower_l", "int, handle", "int", ""},
    {"toupper_l", "int, handle", "int", ""},
    {"__tolower_l", "int, handle", "int", ""},
    {"__toupper_l", "int, handle", "int", ""},
    {"iswalnum_l", "int, handle", "int", ""},
    {"iswalpha_l", "int, handle", "int", ""},
    {"iswblank_l", "int, handle", "int", ""},
    {"iswcntrl_l", "int, handle", "int", ""},
    {"iswdigit_l", "int, handle", "int", ""},
    {"iswgraph_l", "int, handle", "int", ""},
    {"iswlower_l", "int, handle", "int", ""},
    {"iswprint_l", "int, handle", "int", ""},
    {"iswpunct_l", "int, handle", "int", ""},
    {"iswspace_l", "int, handle", "int", ""},
    {"iswupper_l", "int, handle", "int", ""},
    {"iswxdigit_l", "int, handle", "int", ""},
    {"iswctype_l", "int, int, handle", "int", ""},
    {"towlower_l", "int, handle", "int", ""},
    {"towupper_l", "int, handle", "int", ""},
    {"towctrans", "int, handle", "int", ""},
    {"towctrans_l", "int, handle, handle", "int", ""},
    {"wctrans_l", "R str, handle", "ptr", ""},
    {"wctype_l", "R str, handle", "int", ""},
    {"wcscasecmp_l", "R str, R str, handle", "int", "wide"},
    {"wcsncasecmp_l", "R count=min(a2,strlen(a0)+1) nullable-if=a2, R count=min(a2,strlen(a1)+1) nullable-if=a2, int, handle", "int", "wide"},
    {"wcscoll_l", "R str, R str, handle", "int", "wide"},
    {"wcsxfrm_l", "W count=a2 nullable-if=a2, R str, int, handle", "int", "wide"},
    {"wcswcs", "R scan=strlen(a1), R str", "ptr of=a0", "wide"},
    {"wcstoimax", "R str, W bytes=8 nullable into=a0, int", "int", "wide chk=__isoc23_wcstoimax:0/1/2"},
    {"wcstoumax", "R str, W bytes=8 nullable into=a0, int", "int", "wide chk=__isoc23_wcstoumax:0/1/2"},
    {"closedir", "handle releases", "int", ""},
    {"fdopendir", "int", "ptr owned=closedir", ""},
    {"dlclose", "handle", "int", ""},
    {"dlerror", "", "ptr str", ""},
    {"mlock", "handle, int", "int", ""},
    {"munlock", "handle, int", "int", ""},
    {"mprotect", "handle, int, int", "int", ""},
    {"msync", "handle, int, int", "int", ""},
    {"posix_madvise", "handle, int, int", "int", ""},
    {"iconv_close", "handle", "int", ""},
    {"getdate", "R str", "ptr", "unshared=std::get_time"},
    {"times", "W nullable", "int", ""},
    {"clock_getcpuclockid", "int, W bytes=4", "int", ""},
    {"timer_delete", "handle", "int", ""},
    {"timer_getoverrun", "handle", "int", ""},
    {"getpwent", "", "ptr", "unshared"},
    {"getpwuid", "int", "ptr", "unshared=getpwuid_r"},
    {"getgrent", "", "ptr", "unshared"},
    {"getgrgid", "int", "ptr", "unshared=getgrgid_r"},
    {"freeaddrinfo", "handle releases", "void", ""},
    {"gai_strerror", "int", "ptr str", ""},
    {"gethostent", "", "ptr", "unshared"},
    {"getnetbyaddr", "int, int", "ptr", "unshared"},
    {"getnetbyname", "R str", "ptr", "unshared"},
    {"getnetent", "", "ptr", "unshared"},
    {"getprotobynumber", "int", "ptr", "unshared"},
    {"getprotoent", "", "ptr", "unshared"},
    {"getservent", "", "ptr", "unshared"},
    {"inet_ntoa", "other", "ptr str", "unshared=inet_ntop"},
    {"if_nameindex", "", "ptr owned=if_freenameindex", ""},
    {"if_freenameindex", "handle releases", "void", ""},
    {"freeifaddrs", "handle releases", "void", ""},
    {"getifmaddrs", "W bytes=8", "int", ""},
    {"freeifmaddrs", "handle", "void", ""},
    {"__cmsg_nxthdr", "R, R", "ptr of=a0", ""},
    {"hsearch", "other, int", "ptr", "unshared=std::unordered_map"},
    {"insque", "handle kept, handle", "void", ""},
    {"remque", "handle", "void", ""},
    {"twalk", "handle, fn", "void", ""},
    {"glob_b", "R str, int, fn, RW", "int", ""},
    {"scandir_b", "R str, W bytes=8 owner>= 0, fn, fn", "int", ""},
    {"errc", "int, int, R str nullable, ...", "void", "printf=2/3 exits"},
    {"verrc", "int, int, R str nullable, other", "void", "printf=2/3 exits"},
    {"warnc", "int, R str nullable, ...", "void", "printf=1/2"},
    {"vwarnc", "int, R str nullable, other", "void", "printf=1/2"},
    {"err_set_exit", "fn", "void", ""},
    {"err_set_exit_b", "fn", "void", ""},
    {"err_set_file", "handle", "void", ""},
    {"backtrace_from_fp", "handle, W bytes=a2*8, int", "int", ""},
    {"backtrace_async", "W bytes=a1*8, int, W bytes=4 nullable", "int", ""},
    {"backtrace_image_offsets", "R bytes=a2*8, W bytes=a2*20, int", "void", ""},
    {"__darwin_check_fd_set_overflow", "int, handle, int", "int", ""},
    {"kevent64", "int, R bytes=a2*48 nullable-if=a2, int, W bytes=a4*48 nullable-if=a4, int, int, R nullable", "int", ""},
    {"epoll_pwait2", "int, W bytes=a2*12 nullable-if=a2, int, R nullable, R nullable", "int", ""},
    {"eventfd_read", "int, W bytes=8", "int", ""},
    {"posix_spawn_file_actions_init", "W", "int", ""},
    {"posix_spawn_file_actions_destroy", "RW", "int", ""},
    {"posix_spawn_file_actions_addclose", "RW, int", "int", ""},
    {"posix_spawn_file_actions_adddup2", "RW, int, int", "int", ""},
    {"posix_spawn_file_actions_addopen", "RW, int, R str, int, int", "int", ""},
    {"posix_spawn_file_actions_addchdir", "RW, R str", "int", ""},
    {"posix_spawn_file_actions_addfchdir", "RW, int", "int", ""},
    {"posix_spawnattr_init", "W", "int", ""},
    {"posix_spawnattr_destroy", "RW", "int", ""},
    {"posix_spawnattr_getflags", "R, W bytes=2", "int", ""},
    {"posix_spawnattr_getpgroup", "R, W bytes=4", "int", ""},
    {"posix_spawnattr_getsigdefault", "R, W", "int", ""},
    {"posix_spawnattr_getsigmask", "R, W", "int", ""},
    {"posix_spawnattr_getschedparam", "R, W", "int", ""},
    {"posix_spawnattr_getschedpolicy", "R, W bytes=4", "int", ""},
    {"posix_spawnattr_setflags", "RW, int", "int", ""},
    {"posix_spawnattr_setpgroup", "RW, int", "int", ""},
    {"posix_spawnattr_setsigdefault", "RW, R", "int", ""},
    {"posix_spawnattr_setsigmask", "RW, R", "int", ""},
    {"posix_spawnattr_setschedparam", "RW, R", "int", ""},
    {"posix_spawnattr_setschedpolicy", "RW, int", "int", ""},
    {"pthread_self", "", "int", ""},
    {"pthread_equal", "other, other", "int", ""},
    {"pthread_detach", "other", "int", "detaches=0"},
    {"pthread_cancel", "other", "int", ""},
    {"pthread_kill", "other, int", "int", ""},
    {"pthread_exit", "handle kept", "void", "quits=0"},
    {"pthread_getspecific", "int", "ptr", ""},
    {"pthread_setspecific", "int, handle kept", "int", ""},
    {"tss_get", "int", "ptr", ""},
    {"tss_set", "int, handle kept", "int", ""},
    {"pthread_atfork", "fn, fn, fn", "int", ""},
    {"pthread_getschedparam", "other, W bytes=4 nullable, W nullable", "int", ""},
    {"pthread_setschedparam", "other, int, R", "int", ""},
    {"pthread_getcpuclockid", "other, W bytes=4", "int", ""},
    {"pthread_attr_getguardsize", "R, W bytes=8", "int", ""},
    {"pthread_attr_getinheritsched", "R, W bytes=4", "int", ""},
    {"pthread_attr_getschedparam", "R, W", "int", ""},
    {"pthread_attr_getschedpolicy", "R, W bytes=4", "int", ""},
    {"pthread_attr_getscope", "R, W bytes=4", "int", ""},
    {"pthread_attr_getstack", "R, W bytes=8, W bytes=8", "int", ""},
    {"pthread_attr_getstackaddr", "R, W bytes=8", "int", ""},
    {"pthread_attr_setguardsize", "RW, int", "int", ""},
    {"pthread_attr_setinheritsched", "RW, int", "int", ""},
    {"pthread_attr_setschedparam", "RW, R", "int", ""},
    {"pthread_attr_setschedpolicy", "RW, int", "int", ""},
    {"pthread_attr_setscope", "RW, int", "int", ""},
    {"pthread_attr_setstackaddr", "RW, handle", "int", ""},
    {"pthread_condattr_getpshared", "R, W bytes=4", "int", ""},
    {"pthread_condattr_setpshared", "RW, int", "int", ""},
    {"pthread_condattr_getclock", "R, W bytes=4", "int", ""},
    {"pthread_mutex_consistent", "RW", "int", ""},
    {"pthread_mutex_getprioceiling", "R, W bytes=4", "int", ""},
    {"pthread_mutex_setprioceiling", "RW, int, W bytes=4 nullable", "int", ""},
    {"pthread_mutexattr_getprioceiling", "R, W bytes=4", "int", ""},
    {"pthread_mutexattr_getprotocol", "R, W bytes=4", "int", ""},
    {"pthread_mutexattr_getpshared", "R, W bytes=4", "int", ""},
    {"pthread_mutexattr_getrobust", "R, W bytes=4", "int", ""},
    {"pthread_mutexattr_getpolicy_np", "R, W bytes=4", "int", ""},
    {"pthread_mutexattr_setprioceiling", "RW, int", "int", ""},
    {"pthread_mutexattr_setprotocol", "RW, int", "int", ""},
    {"pthread_mutexattr_setrobust", "RW, int", "int", ""},
    {"pthread_mutexattr_setpolicy_np", "RW, int", "int", ""},
    {"pthread_rwlock_timedrdlock", "RW, R", "int", "trylocks=0/shared"},
    {"pthread_rwlock_timedwrlock", "RW, R", "int", "trylocks=0"},
    {"pthread_rwlockattr_init", "W", "int", ""},
    {"pthread_rwlockattr_destroy", "RW", "int", ""},
    {"pthread_rwlockattr_getpshared", "R, W bytes=4", "int", ""},
    {"pthread_rwlockattr_setpshared", "RW, int", "int", ""},
    {"pthread_rwlockattr_getkind_np", "R, W bytes=4", "int", ""},
    {"pthread_rwlockattr_setkind_np", "RW, int", "int", ""},
    {"pthread_barrierattr_init", "W", "int", ""},
    {"pthread_barrierattr_destroy", "RW", "int", ""},
    {"pthread_barrierattr_getpshared", "R, W bytes=4", "int", ""},
    {"pthread_barrierattr_setpshared", "RW, int", "int", ""},
    {"__pthread_register_cancel", "handle", "void", ""},
    {"__pthread_unregister_cancel", "handle", "void", ""},
    {"__pthread_unwind_next", "handle", "void", ""},
    {"sched_rr_get_interval", "int, W", "int", ""},
    {"__sched_cpualloc", "int", "ptr", ""},
    {"__sched_cpufree", "handle", "void", ""},
    {"__sched_cpucount", "int, R bytes=a0", "int", ""},
    {"sem_close", "none", "int", ""},
    {"sem_destroy", "none", "int", ""},
    {"sem_post", "none", "int", ""},
    {"sem_trywait", "none", "int", ""},
    {"sem_wait", "none", "int", ""},
    {"sigqueue", "int, int, other", "int", ""},
    {"__sysv_signal", "int, none nullable", "ptr", "handler"},
});
// clang-format on

// RFC 0057 §3.4: the globals of the C library and their kinds.
// clang-format off
static constexpr auto GlobalExpectations = std::to_array<std::pair<std::string_view, std::string_view>>({
    {"stdin", "handle"},
    {"stdout", "handle"},
    {"stderr", "handle"},
    {"__stdinp", "handle"},
    {"__stdoutp", "handle"},
    {"__stderrp", "handle"},
    {"environ", "strings"},
    {"__environ", "strings"},
    {"tzname", "strings"},
    {"__tzname", "strings"},
    {"optarg", "str"},
    {"suboptarg", "str"},
    {"program_invocation_name", "str"},
    {"program_invocation_short_name", "str"},
    {"sys_errlist", "strings"},
    {"sys_siglist", "strings"},
    {"sys_signame", "strings"},
    {"_CurrentRuneLocale", "object"},
    {"_DefaultRuneLocale", "object"},
});
// clang-format on

TEST(LibrarySpecTest, EveryGlobalRowMatchesItsExpectation) {
  const LibrarySpec &table = LibrarySpec::shipped();
  for (const auto &[name, kind] : GlobalExpectations) {
    const auto row = table.global(name);
    ASSERT_TRUE(row.has_value()) << name;
    EXPECT_EQ(*row, kind) << name;
  }
  EXPECT_EQ(table.globalCount(), GlobalExpectations.size());
  EXPECT_FALSE(table.global("errno").has_value());
}

// RFC 0067 §1: what the grammar gained for locks and threads in C.
TEST(LibrarySpecTest, ThreadGrammar) {
  const LibrarySpec spec =
      parseOk("start_it (w, fn, none) -> int spawns(a0, a1, a2);\n"
              "take_it (rw) -> int trylocks(a0, shared);\n"
              "type the_lock : lock;\n");
  ASSERT_EQ(spec.entries().size(), 2U);
  EXPECT_EQ(renderClauses(spec.entries()[0]), "spawns=0/1/2");
  EXPECT_EQ(renderClauses(spec.entries()[1]), "trylocks=0/shared");
  EXPECT_EQ(spec.type("the_lock"), "lock");
  EXPECT_FALSE(spec.type("another").has_value());
  EXPECT_EQ(LibrarySpec::shipped().type("pthread_mutex_t"), "lock");

  EXPECT_NE(parseError("f (w) -> int locks(a1);\n").find("arguments"),
            std::string::npos);
  EXPECT_NE(parseError("f (w) -> int locks(a0, twice);\n").find("'shared'"),
            std::string::npos);
  EXPECT_NE(
      parseError("f (w) -> int locks(a0) unlocks(a0);\n").find("one thing"),
      std::string::npos);
  EXPECT_NE(parseError("type t : guard;\n").find("'thread'"),
            std::string::npos);
}

// RFC 0057 §4.2: what the grammar gained for contracts.
TEST(LibrarySpecTest, ContractGrammar) {
  const LibrarySpec spec = parseOk(
      "open_it (r:str, handle, w:bytes(*a3), rw:bytes(8)) -> ptr:of(a1);\n"
      "name_of (handle:kept) -> ptr:str;\n"
      "bytes_of (handle, int) -> ptr:bytes(a1*4);\n"
      "global the_log : handle;\n"
      "global the_names : strings;\n");
  ASSERT_EQ(spec.entries().size(), 3U);
  const LibraryEntry &open = spec.entries()[0];
  EXPECT_EQ(renderParams(open), "R str, handle, W bytes=*a3, RW bytes=8");
  EXPECT_EQ(renderResult(open), "ptr of=a1");
  EXPECT_TRUE(open.params[1].handle);
  EXPECT_EQ(open.params[1].access, LibraryParam::Access::None);
  EXPECT_EQ(open.params[1].null, LibraryParam::Null::Allowed);
  EXPECT_EQ(renderParams(spec.entries()[1]), "handle kept");
  EXPECT_EQ(renderResult(spec.entries()[1]), "ptr str");
  EXPECT_EQ(renderResult(spec.entries()[2]), "ptr bytes=a1*4");
  EXPECT_EQ(spec.global("the_log"), "handle");
  EXPECT_EQ(spec.global("the_names"), "strings");
  EXPECT_FALSE(spec.global("open_it").has_value());

  // `*aN` is the integer the argument points to when the call is made.
  const LibTerm::Values values{
      .argument = [](unsigned) -> std::optional<std::int64_t> {
        return std::nullopt;
      },
      .stringLength = [](unsigned) -> std::optional<std::int64_t> {
        return std::nullopt;
      },
      .pointee = [](unsigned index) -> std::optional<std::int64_t> {
        return index == 3 ? std::optional<std::int64_t>(40) : std::nullopt;
      }};
  ASSERT_TRUE(open.params[2].bytes.has_value());
  EXPECT_EQ(open.params[2].bytes->evaluate(values), 40);

  // RFC 0057 amendment 4: the bytes from one pointer argument to another.
  const LibrarySpec ended =
      parseOk("fill_to (w:bytes(a1-a0):null-if-zero(a1-a0), handle) -> int;\n");
  ASSERT_EQ(ended.entries().size(), 1U);
  ASSERT_TRUE(ended.entries()[0].params[0].bytes.has_value());
  const LibTerm &distance = *ended.entries()[0].params[0].bytes;
  EXPECT_EQ(distance.kind, LibTerm::Kind::Distance);
  EXPECT_EQ(distance.arg, 1U);
  EXPECT_EQ(distance.value, 0);
  EXPECT_EQ(renderParams(ended.entries()[0]),
            "W bytes=a1-a0 nullable-if=a1-a0, handle");
  EXPECT_NE(parseError("f (w:bytes(a1-a0), int) -> int;\n")
                .find("a1-a0 of parameter 0 names a non-pointer"),
            std::string::npos);
  EXPECT_NE(
      parseError("f (w:bytes(a0-a2), handle) -> int;\n")
          .find("argument a2 of parameter 0 is past the row's parameters"),
      std::string::npos);

  EXPECT_NE(parseError("f (handle:null-ok) -> int;\n")
                .find("'handle' takes no bytes, string or null flag"),
            std::string::npos);
  EXPECT_NE(parseError("f (handle:bytes(4)) -> int;\n")
                .find("'handle' takes no bytes, string or null flag"),
            std::string::npos);
  EXPECT_NE(parseError("global g : pointer;\n")
                .find("expected 'handle', 'str', 'strings' or 'object'"),
            std::string::npos);
  EXPECT_NE(parseError("global g : str;\nglobal g : str;\n")
                .find("two rows for the global"),
            std::string::npos);
}

TEST(LibrarySpecTest, EveryRowMatchesItsIndependentExpectation) {
  const std::vector<std::span<const Expectation>> tables = {
      HeapExpectations,     StringExpectations, StdioExpectations,
      StdlibExpectations,   UnistdExpectations, SystemExpectations,
      UsersExpectations,    ThreadExpectations, SignalExpectations,
      NetworkExpectations,  WideExpectations,   MathExpectations,
      BuiltinExpectations,  ExitExpectations,   CxxExpectations,
      ContractExpectations,
  };
  std::map<std::string, const LibraryEntry *> rows;
  std::map<std::string, int> overloads;
  for (const LibraryEntry &entry : LibrarySpec::shipped().entries()) {
    const int n = ++overloads[entry.name];
    rows[n == 1 ? entry.name : entry.name + "#" + std::to_string(n)] = &entry;
  }
  std::map<std::string, int> expected;
  for (const std::span<const Expectation> table : tables) {
    for (const Expectation &expectation : table) {
      const std::string key(expectation.name);
      EXPECT_EQ(++expected[key], 1) << "two expectations for " << key;
      const auto it = rows.find(key);
      if (it == rows.end()) {
        ADD_FAILURE() << "no row for the expectation of " << key;
        continue;
      }
      const LibraryEntry &entry = *it->second;
      EXPECT_EQ(renderParams(entry), expectation.params) << key;
      EXPECT_EQ(renderResult(entry), expectation.result) << key;
      EXPECT_EQ(renderClauses(entry), expectation.clauses) << key;
    }
  }
  for (const auto &[key, entry] : rows)
    EXPECT_TRUE(expected.contains(key)) << "row without an expectation: " << key
                                        << " (line " << entry->line << ")";
}

} // namespace weavec::core

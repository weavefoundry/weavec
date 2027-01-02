//===- Explain.cpp - weavec explain ---------------------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `weavec explain` (RFC 0043 §12, RFC 0059 §1): the rules' pages, embedded
// from resources/safe/rules.md. A long page is printed in parts, so that
// whoever looks a rule up reads what it is and the part their code is about.
// The reports of a program that stopped are explained too, from the site's
// page docs/pages/reference/reports.md.
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Command.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/raw_ostream.h"

#include <cstddef>
#include <string>
#include <vector>

namespace weavec::frontend {

#include "ReportsText.inc"
#include "SafeRulesText.inc"
#include "SafeUndefinedText.inc"

/// A page of more lines than this is printed in parts.
static constexpr std::size_t LongPage = 120;

/// Where the pages' links lead (a page is part of the site).
static constexpr llvm::StringLiteral Site = "https://weavec.com";

namespace {

/// A rule's page: its lines before the first heading, and each heading's.
struct Page {
  llvm::StringRef id;
  llvm::StringRef text;
  llvm::StringRef head;
  struct Part {
    llvm::StringRef title;
    llvm::StringRef text;
  };
  std::vector<Part> parts;
  std::size_t lines = 0;
};

} // namespace

/// Splits a text at the lines that `starts` says begin a part, none of them
/// in a block of code. The first is what comes before them.
template <typename Starts>
static std::vector<llvm::StringRef> split(llvm::StringRef text, Starts starts) {
  std::vector<llvm::StringRef> parts;
  bool code = false;
  std::size_t from = 0;
  for (std::size_t at = 0; at < text.size();) {
    const std::size_t end = text.find('\n', at);
    const llvm::StringRef line = text.slice(at, end);
    if (line.starts_with("```"))
      code = !code;
    if (!code && starts(line)) {
      parts.push_back(text.slice(from, at));
      from = at;
    }
    at = end == llvm::StringRef::npos ? text.size() : end + 1;
  }
  parts.push_back(text.substr(from));
  return parts;
}

static std::vector<Page> readPages(llvm::StringRef text) {
  std::vector<Page> pages;
  const std::vector<llvm::StringRef> sections =
      split(text, [](llvm::StringRef line) { return line.starts_with("## "); });
  for (const llvm::StringRef each : llvm::drop_begin(sections)) {
    Page page;
    page.text = each;
    page.id = each.drop_front(3).take_until([](char c) { return c == '\n'; });
    page.lines = each.count('\n');
    const std::vector<llvm::StringRef> parts =
        split(each, [](llvm::StringRef line) {
          return line.starts_with("### ") || line.starts_with("#### ");
        });
    page.head = parts.front();
    for (const llvm::StringRef part : llvm::ArrayRef(parts).drop_front()) {
      const llvm::StringRef title =
          part.take_until([](char c) { return c == '\n'; });
      page.parts.push_back({.title = title.ltrim("# "), .text = part});
    }
    pages.push_back(std::move(page));
  }
  return pages;
}

/// The page of the report `kind` (`bad-cast`), which is a section of the
/// site's; empty for no kind of report.
static llvm::StringRef reportPage(llvm::StringRef kind) {
  const llvm::StringRef text(ReportsTextData, ReportsTextSize);
  const std::string heading = llvm::formatv("### `{0}`\n", kind);
  const std::vector<llvm::StringRef> sections =
      split(text, [](llvm::StringRef line) { return line.starts_with("##"); });
  const auto found = llvm::find_if(sections, [&](llvm::StringRef section) {
    return section.starts_with(heading);
  });
  return found == sections.end() ? llvm::StringRef() : *found;
}

/// `text` without what the site says of the last release, where that differs
/// from this compiler (`<!-- since 0.26.0 -->` to `<!-- /since -->`).
static std::string ofThisVersion(llvm::StringRef text) {
  constexpr llvm::StringLiteral End = "<!-- /since -->";
  std::string kept;
  while (true) {
    const auto [before, note] = text.split("<!-- since ");
    kept += before;
    if (before.size() == text.size())
      return kept;
    text = note.split(End).second;
    // (A note of its own lines leaves no empty ones.)
    if (kept.empty() || kept.back() == '\n')
      text = text.ltrim('\n');
  }
}

/// Prints a part of a page: its links lead to the site from anywhere.
static void print(llvm::StringRef page) {
  const std::string shown = ofThisVersion(page);
  llvm::StringRef text = llvm::StringRef(shown).rtrim();
  while (true) {
    const auto [before, after] = text.split("](/");
    llvm::outs() << before;
    if (before.size() == text.size())
      break;
    llvm::outs() << "](" << Site << '/';
    text = after;
  }
  llvm::outs() << "\n\n";
}

/// Lists some of a page's parts, by their numbers.
static void list(const Page &page, llvm::ArrayRef<Page::Part> parts) {
  llvm::outs() << "This page has more parts:\n";
  for (const Page::Part &part : parts)
    llvm::outs() << llvm::format("%4zu", static_cast<std::size_t>(
                                             &part - page.parts.data() + 1))
                 << (part.text.starts_with("#### ") ? "    " : "  ")
                 << part.title << '\n';
  llvm::outs() << "'weavec explain " << page.id
               << " <number>' prints one, and 'weavec explain " << page.id
               << " all' every one.\n\n";
}

/// `weavec explain <rule>`, with the parts asked for, if any.
static bool explain(const Page &page, llvm::ArrayRef<unsigned> wanted,
                    bool all) {
  if (all || (wanted.empty() && page.lines <= LongPage)) {
    print(page.text);
    return true;
  }
  for (const unsigned part : wanted) {
    if (part == 0 || part > page.parts.size()) {
      llvm::errs() << "weavec: explain: '" << page.id << "' has parts 1 to "
                   << page.parts.size() << ", and no " << part << '\n';
      return false;
    }
    print(page.parts[part - 1].text);
  }
  if (!wanted.empty())
    return true;
  print(page.head);
  list(page, page.parts);
  return true;
}

/// `weavec explain <rule> c++`: what the rule is, and its part about C++. (A
/// page with no such part is about both.)
static void explainCxx(const Page &page) {
  const auto part = llvm::find_if(page.parts, [](const Page::Part &each) {
    return each.title == "In C++";
  });
  if (part == page.parts.end()) {
    explain(page, {}, /*all=*/false);
    return;
  }
  const llvm::ArrayRef<Page::Part> within =
      llvm::ArrayRef(page.parts)
          .drop_front(static_cast<std::size_t>(part - page.parts.begin()) + 1)
          .take_while([](const Page::Part &each) {
            return each.text.starts_with("#### ");
          });
  print(page.head);
  print(part->text);
  std::size_t lines = 0;
  for (const Page::Part &each : within)
    lines += each.text.count('\n');
  if (lines <= LongPage) {
    for (const Page::Part &each : within)
      print(each.text);
    return;
  }
  list(page, within);
}

int runExplain(llvm::ArrayRef<const char *> operands) {
  const llvm::StringRef text(SafeRulesTextData, SafeRulesTextSize);
  // RFC 0051 §10: the list of undefined behavior and what keeps a safe
  // function from each.
  if (operands.size() == 1 && llvm::StringRef(operands[0]) == "undefined") {
    print(llvm::StringRef(SafeUndefinedTextData, SafeUndefinedTextSize));
    return 0;
  }
  if (operands.size() == 1 && llvm::StringRef(operands[0]) == "all") {
    print(text);
    return 0;
  }
  const std::vector<Page> pages = readPages(text);
  const auto asksHelp = [](llvm::StringRef operand) {
    return operand == "--help" || operand == "-h";
  };
  if (operands.empty() || asksHelp(operands[0])) {
    llvm::outs()
        << "The rules of Safe C and Safe C++ ('safe-cxx' introduces the C++ "
           "ones, 'fix' the fixes errors carry); 'weavec explain <rule>' "
           "explains one, 'weavec explain <rule> c++' what it says of C++, "
           "'weavec explain all' every one, and "
           "'weavec explain undefined' the list of undefined behavior and "
           "what keeps a safe function from each. A report of a program that "
           "stopped is explained by its kind ('weavec explain bad-cast'):\n";
    for (const Page &page : pages)
      llvm::outs() << "  " << page.id << '\n';
    return 0;
  }
  bool ok = true;
  for (std::size_t at = 0; at < operands.size();) {
    llvm::StringRef id(operands[at++]);
    id.consume_front("weavec-safe:");
    // What follows a rule: numbers of its parts, `c++`, or `all`.
    llvm::SmallVector<unsigned, 4> wanted;
    bool all = false;
    bool cxx = false;
    for (unsigned part = 0; at < operands.size(); ++at) {
      const llvm::StringRef operand(operands[at]);
      if (operand == "all")
        all = true;
      else if (operand == "c++")
        cxx = true;
      else if (llvm::to_integer(operand, part, 10))
        wanted.push_back(part);
      else
        break;
    }
    const auto found =
        llvm::find_if(pages, [&](const Page &page) { return page.id == id; });
    if (found == pages.end()) {
      if (const llvm::StringRef report = reportPage(id); !report.empty()) {
        print(report);
        continue;
      }
      llvm::errs() << "weavec: explain: no rule or report '" << id
                   << "'; 'weavec explain' lists the rules\n";
      ok = false;
      continue;
    }
    if (cxx && !all) {
      explainCxx(*found);
      if (wanted.empty())
        continue;
    }
    ok &= explain(*found, wanted, all);
  }
  return ok ? 0 : 1;
}

} // namespace weavec::frontend

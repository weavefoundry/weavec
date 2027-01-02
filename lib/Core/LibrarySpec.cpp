//===- LibrarySpec.cpp - The C library table of the guards ----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0036 §6. The parser reads the `LibrarySpec.txt` syntax documented at
// the top of that file: comments and continuations are removed first, giving
// logical lines that each hold one entry; each entry is parsed by recursive
// descent and validated on its own, and the aliases are indexed last.
//
//===----------------------------------------------------------------------===//

#include "weavec/Core/LibrarySpec.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <limits>
#include <set>
#include <utility>

namespace weavec::core {

//===----------------------------------------------------------------------===//
// LibTerm
//===----------------------------------------------------------------------===//

LibTerm LibTerm::constant(std::int64_t value) {
  return LibTerm{.kind = Kind::Constant, .value = value};
}

LibTerm LibTerm::argument(unsigned index) {
  return LibTerm{.kind = Kind::Argument,
                 .arg = static_cast<std::uint8_t>(index)};
}

LibTerm LibTerm::stringLength(unsigned index) {
  return LibTerm{.kind = Kind::StringLength,
                 .arg = static_cast<std::uint8_t>(index)};
}

LibTerm LibTerm::pointee(unsigned index) {
  return LibTerm{.kind = Kind::Pointee,
                 .arg = static_cast<std::uint8_t>(index)};
}

LibTerm LibTerm::distance(unsigned end, unsigned start) {
  return LibTerm{.kind = Kind::Distance,
                 .value = static_cast<std::int64_t>(start),
                 .arg = static_cast<std::uint8_t>(end)};
}

static LibTerm binary(LibTerm::Kind kind, LibTerm left, LibTerm right) {
  LibTerm term{.kind = kind};
  term.operands.push_back(std::move(left));
  term.operands.push_back(std::move(right));
  return term;
}

LibTerm LibTerm::product(LibTerm left, LibTerm right) {
  return binary(Kind::Product, std::move(left), std::move(right));
}

LibTerm LibTerm::sum(LibTerm left, LibTerm right) {
  return binary(Kind::Sum, std::move(left), std::move(right));
}

LibTerm LibTerm::difference(LibTerm left, std::int64_t right) {
  LibTerm term{.kind = Kind::Difference, .value = right};
  term.operands.push_back(std::move(left));
  return term;
}

LibTerm LibTerm::min(LibTerm left, LibTerm right) {
  return binary(Kind::Min, std::move(left), std::move(right));
}

LibTerm LibTerm::quotient(LibTerm left, std::int64_t divisor) {
  LibTerm term{.kind = Kind::Quotient, .value = divisor};
  term.operands.push_back(std::move(left));
  return term;
}

static bool isAdditive(const LibTerm &term) {
  return term.kind == LibTerm::Kind::Sum ||
         term.kind == LibTerm::Kind::Difference ||
         term.kind == LibTerm::Kind::Distance;
}

static std::string parenthesised(const LibTerm &term, bool needed) {
  return needed ? "(" + term.str() + ")" : term.str();
}

std::string LibTerm::str() const {
  switch (kind) {
  case Kind::Constant:
    return std::to_string(value);
  case Kind::Argument:
    return "a" + std::to_string(arg);
  case Kind::StringLength:
    return "strlen(a" + std::to_string(arg) + ")";
  case Kind::Pointee:
    return "*a" + std::to_string(arg);
  case Kind::Distance:
    return "a" + std::to_string(arg) + "-a" + std::to_string(value);
  case Kind::Product:
    return parenthesised(operands[0], isAdditive(operands[0])) + "*" +
           parenthesised(operands[1], isAdditive(operands[1]) ||
                                          operands[1].kind == Kind::Product);
  case Kind::Sum:
    return operands[0].str() + "+" +
           parenthesised(operands[1], isAdditive(operands[1]));
  case Kind::Difference:
    return operands[0].str() + "-" + std::to_string(value);
  case Kind::Min:
    return "min(" + operands[0].str() + "," + operands[1].str() + ")";
  case Kind::Quotient:
    return parenthesised(operands[0], isAdditive(operands[0])) + "/" +
           std::to_string(value);
  }
  return {};
}

static std::optional<std::int64_t>
ask(const std::function<std::optional<std::int64_t>(unsigned)> &function,
    unsigned index) {
  return function ? function(index) : std::nullopt;
}

static std::optional<std::int64_t> checkedAdd(std::int64_t left,
                                              std::int64_t right) {
  constexpr auto Max = std::numeric_limits<std::int64_t>::max();
  constexpr auto Min = std::numeric_limits<std::int64_t>::min();
  if ((right > 0 && left > Max - right) || (right < 0 && left < Min - right))
    return std::nullopt;
  return left + right;
}

static std::optional<std::int64_t> checkedMultiply(std::int64_t left,
                                                   std::int64_t right) {
  if (left == 0 || right == 0)
    return 0;
  constexpr auto Max = std::numeric_limits<std::int64_t>::max();
  constexpr auto Min = std::numeric_limits<std::int64_t>::min();
  // Decide overflow before multiplying: signed overflow is undefined.
  bool overflows = false;
  if (left > 0)
    overflows = right > 0 ? left > Max / right : right < Min / left;
  else
    overflows = right > 0 ? left < Min / right : left < Max / right;
  if (overflows)
    return std::nullopt;
  return left * right;
}

std::optional<std::int64_t> LibTerm::evaluate(const Values &values) const {
  switch (kind) {
  case Kind::Constant:
    return value;
  case Kind::Argument:
    return ask(values.argument, arg);
  case Kind::StringLength:
    return ask(values.stringLength, arg);
  case Kind::Pointee:
    return ask(values.pointee, arg);
  // Two addresses, which only the running program has.
  case Kind::Distance:
    return std::nullopt;
  case Kind::Difference: {
    const auto left = operands[0].evaluate(values);
    if (!left || value == std::numeric_limits<std::int64_t>::min())
      return std::nullopt;
    return checkedAdd(*left, -value);
  }
  case Kind::Quotient: {
    const auto left = operands[0].evaluate(values);
    if (!left || value <= 0)
      return std::nullopt;
    // Rounded down, as a mathematical integer.
    return *left >= 0 ? *left / value : -((-*left + value - 1) / value);
  }
  case Kind::Product:
  case Kind::Sum:
  case Kind::Min: {
    const auto left = operands[0].evaluate(values);
    const auto right = operands[1].evaluate(values);
    if (!left || !right)
      return std::nullopt;
    if (kind == Kind::Min)
      return std::min(*left, *right);
    return kind == Kind::Sum ? checkedAdd(*left, *right)
                             : checkedMultiply(*left, *right);
  }
  }
  return std::nullopt;
}

//===----------------------------------------------------------------------===//
// Entries and matches
//===----------------------------------------------------------------------===//

const LibraryParam *LibraryEntry::param(unsigned index) const noexcept {
  return index < params.size() ? &params[index] : nullptr;
}

std::string_view LibraryEntry::releaser() const noexcept {
  if (!releasedBy.empty())
    return releasedBy;
  for (const LibraryParam &param : params)
    if (!param.releasedBy.empty())
      return param.releasedBy;
  return {};
}

std::string_view LibraryEntry::storedReleaser() const noexcept {
  for (const LibraryParam &param : params)
    if (param.owner && param.releasedBy != "free")
      return param.releasedBy;
  return {};
}

std::optional<unsigned> LibraryEntry::firstWritten() const noexcept {
  for (unsigned index = 0; index < params.size(); ++index)
    if (params[index].type == LibraryParam::Type::Pointer &&
        (params[index].access == LibraryParam::Access::Write ||
         params[index].access == LibraryParam::Access::ReadWrite))
      return index;
  return std::nullopt;
}

std::optional<unsigned> LibraryEntry::stopsWithin() const noexcept {
  if (result != Result::Int)
    return std::nullopt;
  const auto length = [](const LibTerm &term) -> std::optional<unsigned> {
    return term.kind == LibTerm::Kind::StringLength
               ? std::optional<unsigned>(term.arg)
               : std::nullopt;
  };
  if (value) {
    if (value->kind != LibTerm::Kind::Min)
      return length(*value);
    const std::optional<unsigned> first = length(value->operands[0]);
    return first ? first : length(value->operands[1]);
  }
  // An integer result is where the scan stopped; with no `bytes` or `count`,
  // it is the string's.
  for (unsigned index = 0; index < params.size(); ++index)
    if (params[index].scan && !params[index].bytes && !params[index].count)
      return index;
  return std::nullopt;
}

bool LibraryEntry::wrapperTakesLimit() const noexcept {
  return (wrapper && wrapper->limit) ||
         std::ranges::any_of(chk, [](const LibraryChk &each) {
           return each.sizeArgument >= 0;
         });
}

int LibraryMatch::rowArgument(unsigned callArgument) const noexcept {
  if (alias == nullptr)
    return static_cast<int>(callArgument);
  const std::vector<std::int8_t> &map = alias->argumentOf;
  if (callArgument < map.size())
    return map[callArgument];
  if (entry == nullptr || !entry->variadic || map.empty() || map.back() < 0)
    return -1;
  return map.back() + static_cast<int>(callArgument - map.size()) + 1;
}

int LibraryMatch::callArgument(unsigned rowArg) const noexcept {
  if (alias == nullptr)
    return static_cast<int>(rowArg);
  const std::vector<std::int8_t> &map = alias->argumentOf;
  for (std::size_t i = 0; i < map.size(); ++i)
    if (std::cmp_equal(map[i], rowArg))
      return static_cast<int>(i);
  if (entry == nullptr || !entry->variadic || map.empty() || map.back() < 0 ||
      std::cmp_less_equal(rowArg, map.back()))
    return -1;
  return static_cast<int>(map.size()) - 1 +
         (static_cast<int>(rowArg) - map.back());
}

//===----------------------------------------------------------------------===//
// Lexical helpers
//===----------------------------------------------------------------------===//

namespace {
/// One logical line: an entry, with comments removed and continuations
/// joined, and the physical line of each character.
struct LogicalLine {
  std::string text;
  std::vector<unsigned> lines;
};
} // namespace

static std::vector<LogicalLine> logicalLines(std::string_view text) {
  std::vector<LogicalLine> result;
  LogicalLine current;
  unsigned number = 0;
  std::size_t start = 0;
  while (start <= text.size()) {
    std::size_t end = text.find('\n', start);
    if (end == std::string_view::npos)
      end = text.size();
    ++number;
    std::string_view physical = text.substr(start, end - start);
    if (const auto hash = physical.find('#'); hash != std::string_view::npos)
      physical = physical.substr(0, hash);
    while (!physical.empty() &&
           (physical.back() == ' ' || physical.back() == '\t' ||
            physical.back() == '\r'))
      physical.remove_suffix(1);
    const bool continues = !physical.empty() && physical.back() == '\\';
    if (continues)
      physical.remove_suffix(1);
    for (const char c : physical) {
      current.text += c == '\t' ? ' ' : c;
      current.lines.push_back(number);
    }
    if (continues) {
      current.text += ' ';
      current.lines.push_back(number);
    } else {
      result.push_back(std::move(current));
      current = {};
    }
    if (end == text.size())
      break;
    start = end + 1;
  }
  if (!current.text.empty())
    result.push_back(std::move(current));
  return result;
}

static bool isDigit(char c) {
  return c >= '0' && c <= '9';
}
static bool isIdentifierStart(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}
static bool isIdentifierChar(char c) {
  return isIdentifierStart(c) || isDigit(c);
}

static bool isIdentifier(std::string_view text) {
  return !text.empty() && isIdentifierStart(text.front()) &&
         std::ranges::all_of(text, isIdentifierChar);
}

namespace {
/// Reads terms from `text` starting at `pos`, advancing `pos`.
class TermReader {
public:
  TermReader(std::string_view text, std::size_t &pos) : text(text), pos(pos) {}

  std::optional<LibTerm> read() { return sum(); }
  [[nodiscard]] const std::string &error() const { return message; }

private:
  std::string_view text;
  std::size_t &pos;
  std::string message;

  void skipSpace() {
    while (pos < text.size() && text[pos] == ' ')
      ++pos;
  }
  bool accept(std::string_view token) {
    skipSpace();
    if (text.substr(pos).starts_with(token)) {
      pos += token.size();
      return true;
    }
    return false;
  }
  std::optional<LibTerm> fail(std::string why) {
    if (message.empty())
      message = std::move(why);
    return std::nullopt;
  }
  std::optional<std::int64_t> number() {
    skipSpace();
    if (pos >= text.size() || !isDigit(text[pos]))
      return std::nullopt;
    std::int64_t value = 0;
    while (pos < text.size() && isDigit(text[pos])) {
      const auto digit = static_cast<std::int64_t>(text[pos++] - '0');
      if (value > (std::numeric_limits<std::int64_t>::max() - digit) / 10)
        return std::nullopt;
      value = (value * 10) + digit;
    }
    return value;
  }
  std::optional<unsigned> argumentIndex() {
    if (!accept("a"))
      return std::nullopt;
    const auto index = number();
    if (!index || *index > 255)
      return std::nullopt;
    return static_cast<unsigned>(*index);
  }
  std::optional<LibTerm> sum() {
    auto left = product();
    while (left) {
      if (accept("+")) {
        auto right = product();
        if (!right)
          return std::nullopt;
        left = LibTerm::sum(std::move(*left), std::move(*right));
      } else if (accept("-")) {
        // RFC 0057 amendment 4: `aE-aS`, the bytes from one pointer
        // argument to another.
        skipSpace();
        if (pos + 1 < text.size() && text[pos] == 'a' &&
            isDigit(text[pos + 1])) {
          const auto start = argumentIndex();
          if (!start || left->kind != LibTerm::Kind::Argument)
            return fail("expected 'aN-aM' of two pointer arguments in a term");
          left = LibTerm::distance(left->arg, *start);
          continue;
        }
        const auto right = number();
        if (!right)
          return fail("expected an integer after '-' in a term");
        left = LibTerm::difference(std::move(*left), *right);
      } else {
        break;
      }
    }
    return left;
  }
  std::optional<LibTerm> product() {
    auto left = atom();
    while (left) {
      if (accept("*")) {
        auto right = atom();
        if (!right)
          return std::nullopt;
        left = LibTerm::product(std::move(*left), std::move(*right));
      } else if (accept("/")) {
        const auto right = number();
        if (!right || *right <= 0)
          return fail("expected a positive integer after '/' in a term");
        left = LibTerm::quotient(std::move(*left), *right);
      } else {
        break;
      }
    }
    return left;
  }
  std::optional<LibTerm> atom() {
    skipSpace();
    if (pos >= text.size())
      return fail("expected a term");
    if (isDigit(text[pos])) {
      const auto value = number();
      if (!value)
        return fail("integer out of range in a term");
      return LibTerm::constant(*value);
    }
    if (accept("(")) {
      auto inner = sum();
      if (inner && !accept(")"))
        return fail("expected ')' in a term");
      return inner;
    }
    if (accept("strlen(")) {
      const auto index = argumentIndex();
      if (!index || !accept(")"))
        return fail("expected 'strlen(aN)'");
      return LibTerm::stringLength(*index);
    }
    if (accept("min(")) {
      auto left = sum();
      if (!left)
        return std::nullopt;
      if (!accept(","))
        return fail("expected ',' in 'min(…)'");
      auto right = sum();
      if (!right)
        return std::nullopt;
      if (!accept(")"))
        return fail("expected ')' after 'min(…'");
      return LibTerm::min(std::move(*left), std::move(*right));
    }
    if (text[pos] == 'a' && pos + 1 < text.size() && isDigit(text[pos + 1])) {
      const auto index = argumentIndex();
      if (!index)
        return fail("argument index out of range in a term");
      return LibTerm::argument(*index);
    }
    // RFC 0057 §4.2: the integer an argument points to.
    if (text[pos] == '*' && pos + 2 < text.size() && text[pos + 1] == 'a' &&
        isDigit(text[pos + 2])) {
      ++pos;
      const auto index = argumentIndex();
      if (!index)
        return fail("argument index out of range in a term");
      return LibTerm::pointee(*index);
    }
    return fail("expected a term");
  }
};
} // namespace

std::optional<LibTerm> LibTerm::parse(std::string_view text,
                                      std::string &error) {
  std::size_t pos = 0;
  TermReader reader(text, pos);
  auto term = reader.read();
  while (pos < text.size() && text[pos] == ' ')
    ++pos;
  if (term && pos != text.size()) {
    error = "unexpected '" + std::string(text.substr(pos)) + "' after a term";
    return std::nullopt;
  }
  if (!term)
    error = reader.error().empty() ? "expected a term" : reader.error();
  return term;
}

//===----------------------------------------------------------------------===//
// The parser
//===----------------------------------------------------------------------===//

class LibrarySpecParser {
public:
  explicit LibrarySpecParser(LibrarySpec &spec) : spec(spec) {}

  bool parse(std::string_view text);
  [[nodiscard]] const std::string &error() const { return message; }

private:
  LibrarySpec &spec;
  std::string message;
  const LogicalLine *line = nullptr;
  std::size_t pos = 0;
  /// The entry being parsed, for messages.
  std::string entryName;

  bool fail(const std::string &why) {
    if (!message.empty())
      return false;
    unsigned number = 0;
    if (line != nullptr && !line->lines.empty())
      number = line->lines[std::min(pos, line->lines.size() - 1)];
    message = "LibrarySpec.txt:" + std::to_string(number) + ": ";
    if (!entryName.empty())
      message += "'" + entryName + "': ";
    message += why;
    return false;
  }
  void skipSpace() {
    while (pos < line->text.size() && line->text[pos] == ' ')
      ++pos;
  }
  bool atEnd() {
    skipSpace();
    return pos >= line->text.size();
  }
  bool accept(char c) {
    skipSpace();
    if (pos >= line->text.size() || line->text[pos] != c)
      return false;
    ++pos;
    return true;
  }
  bool accept(std::string_view token) {
    skipSpace();
    if (!std::string_view(line->text).substr(pos).starts_with(token))
      return false;
    pos += token.size();
    return true;
  }
  bool expect(char c, std::string_view context) {
    if (accept(c))
      return true;
    return fail("expected '" + std::string(1, c) + "' " + std::string(context));
  }
  /// A keyword or flag: `[A-Za-z0-9_-]+`.
  std::string word() {
    skipSpace();
    const std::size_t begin = pos;
    while (pos < line->text.size() &&
           (isIdentifierChar(line->text[pos]) || line->text[pos] == '-'))
      ++pos;
    return line->text.substr(begin, pos - begin);
  }
  std::optional<std::string> name(std::string_view what) {
    std::string text = word();
    if (!isIdentifier(text)) {
      fail("expected " + std::string(what) +
           (text.empty() ? "" : ", found '" + text + "'"));
      return std::nullopt;
    }
    return text;
  }
  std::optional<std::uint32_t> integer(std::string_view what,
                                       std::uint32_t limit) {
    skipSpace();
    const std::size_t begin = pos;
    std::uint64_t value = 0;
    while (pos < line->text.size() && isDigit(line->text[pos]) &&
           value <= limit)
      value = (value * 10) + static_cast<unsigned>(line->text[pos++] - '0');
    if (pos == begin) {
      fail("expected " + std::string(what));
      return std::nullopt;
    }
    if (value > limit) {
      fail(std::string(what) + " out of range");
      return std::nullopt;
    }
    return static_cast<std::uint32_t>(value);
  }
  std::optional<std::uint8_t> index(std::string_view what) {
    const auto value = integer(what, 255);
    if (!value)
      return std::nullopt;
    return static_cast<std::uint8_t>(*value);
  }
  std::optional<LibTerm> term(std::string_view where) {
    TermReader reader(line->text, pos);
    auto result = reader.read();
    if (!result)
      fail(reader.error() + " in '" + std::string(where) + "(…)'");
    return result;
  }
  std::optional<LibTerm> parenthesisedTerm(std::string_view flag) {
    if (!expect('(', "after '" + std::string(flag) + "'"))
      return std::nullopt;
    auto result = term(flag);
    if (!result ||
        !expect(')', "after the term of '" + std::string(flag) + "'"))
      return std::nullopt;
    return result;
  }

  bool parseEntry();
  bool parseClass(bool function);
  std::optional<unsigned> namedArgument(const LibraryEntry &entry);
  bool parseSpawn(LibraryEntry &entry);
  bool parseThread(LibraryEntry &entry, const std::string &clause,
                   LibThread::Does does);
  std::optional<LibraryParam> parseParam();
  bool parseResult(LibraryEntry &entry);
  bool ownerCondition(LibraryParam &param);
  bool parseRequests(LibraryEntry &entry);
  bool parseClause(LibraryEntry &entry, const std::string &clause);
  bool validateTerm(const LibraryEntry &entry, const LibTerm &value,
                    std::string_view where);
  bool validateEntry(const LibraryEntry &entry);
};

/// `(a1, w 0x5413: winsize, 0x5414: winsize)`.
bool LibrarySpecParser::parseRequests(LibraryEntry &entry) {
  if (!entry.requests.empty())
    return fail("duplicate clause 'requests'");
  if (!expect('(', "after 'requests'") || !accept('a'))
    return fail("expected 'requests(aN, ...)'");
  const auto argument = index("an argument index");
  if (!argument || !entry.variadic || *argument >= entry.params.size())
    return fail("'requests' names an argument of a variadic row");
  entry.requestArgument = *argument;
  while (accept(',')) {
    LibraryEntry::Request request;
    std::string number = word();
    if (number == "w") {
      request.writes = true;
      number = word();
    }
    const bool hex = number.starts_with("0x");
    const char *first = number.data() + (hex ? 2 : 0);
    const char *last = number.data() + number.size();
    const auto [end, problem] =
        std::from_chars(first, last, request.number, hex ? 16 : 10);
    if (problem != std::errc() || end != last)
      return fail("expected a request's number, found '" + number + "'");
    if (!expect(':', "after a request's number"))
      return false;
    auto type = name("the type of what the request is given");
    if (!type)
      return false;
    request.type = std::move(*type);
    entry.requests.push_back(std::move(request));
  }
  if (entry.requests.empty())
    return fail("'requests' names no request");
  return expect(')', "after 'requests(…'");
}

/// `== 0`, `>= 0` or `!= 0`, and the function that releases the block, up to
/// the `)` of `owner(`.
bool LibrarySpecParser::ownerCondition(LibraryParam &param) {
  skipSpace();
  const std::string_view rest = std::string_view(line->text).substr(pos);
  for (const std::string_view with : {"== 0", ">= 0", "!= 0"})
    if (rest.starts_with(with)) {
      param.ownerWith = with;
      pos += with.size();
    }
  if (param.ownerWith.empty())
    return fail("expected '== 0', '>= 0' or '!= 0' after 'owner('");
  if (accept(',')) {
    auto releases = name("the function that releases the block");
    if (!releases)
      return false;
    param.releasedBy = std::move(*releases);
  }
  return expect(')', "after 'owner(== 0'");
}

std::optional<LibraryParam> LibrarySpecParser::parseParam() {
  LibraryParam param;
  const std::string head = word();
  if (head == "int") {
    param.type = LibraryParam::Type::Int;
    return param;
  }
  if (head == "other") {
    param.type = LibraryParam::Type::Other;
    return param;
  }
  if (head == "fn") {
    param.type = LibraryParam::Type::Function;
    return param;
  }
  param.type = LibraryParam::Type::Pointer;
  if (head == "r") {
    param.access = LibraryParam::Access::Read;
  } else if (head == "w") {
    param.access = LibraryParam::Access::Write;
  } else if (head == "rw") {
    param.access = LibraryParam::Access::ReadWrite;
  } else if (head == "none") {
    param.access = LibraryParam::Access::None;
  } else if (head == "handle") {
    // RFC 0057 §4.2: no byte of the caller's, and null is allowed.
    param.access = LibraryParam::Access::None;
    param.null = LibraryParam::Null::Allowed;
    param.handle = true;
  } else {
    fail("expected a parameter, found '" + head + "'");
    return std::nullopt;
  }
  std::set<std::string> seen;
  while (accept(':')) {
    const std::string flag = word();
    if (!seen.insert(flag).second) {
      fail("duplicate flag '" + flag + "'");
      return std::nullopt;
    }
    if (flag == "bytes" || flag == "count") {
      auto value = parenthesisedTerm(flag);
      if (!value)
        return std::nullopt;
      (flag == "bytes" ? param.bytes : param.count) = std::move(*value);
    } else if (flag == "str") {
      param.string = true;
    } else if (flag == "scan") {
      skipSpace();
      if (pos < line->text.size() && line->text[pos] == '(') {
        auto value = parenthesisedTerm(flag);
        if (!value)
          return std::nullopt;
        param.scan = std::move(*value);
      } else {
        param.scan = LibTerm::constant(1);
      }
    } else if (flag == "null-ok") {
      param.null = LibraryParam::Null::Allowed;
    } else if (flag == "null-if-zero") {
      auto value = parenthesisedTerm(flag);
      if (!value)
        return std::nullopt;
      param.null = LibraryParam::Null::AllowedIfZero;
      param.zeroTerm = std::move(*value);
    } else if (flag == "release") {
      param.effect = LibraryParam::Effect::Release;
    } else if (flag == "realloc") {
      param.effect = LibraryParam::Effect::Realloc;
    } else if (flag == "owner") {
      param.owner = true;
      if (accept('(') && !ownerCondition(param))
        return std::nullopt;
    } else if (flag == "kept") {
      param.kept = true;
    } else if (flag == "into") {
      if (!expect('(', "after 'into'") || !accept('a')) {
        fail("expected 'into(aN)'");
        return std::nullopt;
      }
      const auto argument = index("an argument index");
      if (!argument || !expect(')', "after 'into(aN'"))
        return std::nullopt;
      param.into = argument;
    } else {
      fail("unknown parameter flag '" + flag + "'");
      return std::nullopt;
    }
  }
  if (seen.contains("null-ok") && seen.contains("null-if-zero")) {
    fail("'null-ok' and 'null-if-zero' exclude each other");
    return std::nullopt;
  }
  if (param.bytes && param.count) {
    fail("'bytes' and 'count' exclude each other");
    return std::nullopt;
  }
  if (param.handle &&
      (param.bytes || param.count || param.string || param.scan ||
       seen.contains("null-ok") || seen.contains("null-if-zero"))) {
    fail("'handle' takes no bytes, string or null flag");
    return std::nullopt;
  }
  if (param.string && param.access != LibraryParam::Access::Read &&
      param.access != LibraryParam::Access::ReadWrite) {
    fail("'str' needs 'r' or 'rw'");
    return std::nullopt;
  }
  if (param.scan && param.access != LibraryParam::Access::Read) {
    fail("'scan' needs 'r'");
    return std::nullopt;
  }
  return param;
}

bool LibrarySpecParser::parseResult(LibraryEntry &entry) {
  const std::string kind = word();
  if (kind == "void") {
    entry.result = LibraryEntry::Result::Void;
  } else if (kind == "ptr") {
    entry.result = LibraryEntry::Result::Pointer;
    // RFC 0057 §4.2: `ptr:str`, `ptr:bytes(t)`, `ptr:of(aN)`, in any
    // order after `owned`.
    std::set<std::string> seen;
    while (accept(':')) {
      const std::string flag = word();
      if (!seen.insert(flag).second)
        return fail("duplicate result flag '" + flag + "'");
      if (flag == "owned") {
        entry.owned = true;
        if (accept('(')) {
          auto releases = name("the function that releases the block");
          if (!releases || !expect(')', "after 'owned(NAME'"))
            return false;
          entry.releasedBy = std::move(*releases);
        }
      } else if (flag == "owned-if-null") {
        if (!expect('(', "after 'owned-if-null'") || !accept('a'))
          return fail("expected 'owned-if-null(aN)' after 'ptr:'");
        const auto argument = index("an argument index");
        if (!argument || !expect(')', "after 'owned-if-null(aN'"))
          return false;
        entry.ownedIfNull = argument;
      } else if (flag == "str") {
        entry.resultString = true;
      } else if (flag == "bytes") {
        entry.resultBytes = parenthesisedTerm("bytes");
        if (!entry.resultBytes)
          return false;
      } else if (flag == "of" || flag == "is" || flag == "over") {
        if (!expect('(', "after '" + flag + "'") || !accept('a'))
          return fail("expected '" + flag + "(aN)' after 'ptr:'");
        const auto argument = index("an argument index");
        if (!argument || !expect(')', "after '" + flag + "(aN'"))
          return false;
        (flag == "over" ? entry.resultOver : entry.resultOf) = argument;
        entry.resultIsArgument = entry.resultIsArgument || flag == "is";
      } else if (flag == "table") {
        if (!expect('(', "after 'table'"))
          return false;
        const auto below = integer("the bytes before the table's zero", 65536);
        if (!below || !expect(',', "after the bytes before the table's zero"))
          return false;
        const auto from = integer("the bytes from the table's zero on", 65536);
        if (!from || !expect(')', "after 'table(M, N'"))
          return false;
        entry.resultTable = LibTable{.below = *below, .from = *from};
      } else {
        return fail("expected 'owned', 'str', 'bytes(…)', 'of(aN)', "
                    "'over(aN)', 'is(aN)' or 'table(M, N)' after 'ptr:'");
      }
    }
    if (entry.resultString && entry.resultBytes)
      return fail("'ptr:str' and 'ptr:bytes' exclude each other");
    if (entry.owned && entry.resultOf)
      return fail("'ptr:owned' and 'ptr:of' exclude each other");
    if (entry.resultOver && !entry.owned)
      return fail("'ptr:over' needs 'ptr:owned'");
  } else if (kind == "int") {
    entry.result = LibraryEntry::Result::Int;
    if (accept(':')) {
      if (word() != "value")
        return fail("expected 'value(…)' after 'int:'");
      entry.value = parenthesisedTerm("value");
      if (!entry.value)
        return false;
    }
  } else {
    return fail("expected 'void', 'int' or 'ptr', found '" + kind + "'");
  }
  return true;
}

/// RFC 0067 §1: what `clause` says a function does with a lock or a thread.
static std::optional<LibThread::Does> threadClause(std::string_view clause) {
  using Does = LibThread::Does;
  static constexpr std::array<std::pair<std::string_view, Does>, 9> Clauses{{
      {"locks", Does::Locks},
      {"trylocks", Does::TryLocks},
      {"unlocks", Does::Unlocks},
      {"waits", Does::Waits},
      {"makeslock", Does::MakesLock},
      {"joins", Does::Joins},
      {"detaches", Does::Detaches},
      {"quits", Does::Quits},
      {"once", Does::Once},
  }};
  for (const auto &[name, does] : Clauses)
    if (name == clause)
      return does;
  return std::nullopt;
}

std::optional<unsigned>
LibrarySpecParser::namedArgument(const LibraryEntry &entry) {
  const std::optional<LibTerm> named = term("argument");
  if (!named)
    return std::nullopt;
  if (named->kind != LibTerm::Kind::Argument ||
      named->arg >= entry.params.size()) {
    fail("expected one of the row's arguments ('aN')");
    return std::nullopt;
  }
  return named->arg;
}

/// `spawns`, or `spawns(aH, aF, aG)`.
bool LibrarySpecParser::parseSpawn(LibraryEntry &entry) {
  if (!accept('('))
    return true;
  const auto handle = namedArgument(entry);
  if (!handle || !expect(',', "in 'spawns'"))
    return false;
  const auto function = namedArgument(entry);
  if (!function || !expect(',', "in 'spawns'"))
    return false;
  const auto argument = namedArgument(entry);
  if (!argument || !expect(')', "after 'spawns(…'"))
    return false;
  entry.spawn =
      LibSpawn{.handle = *handle, .function = *function, .argument = *argument};
  return true;
}

bool LibrarySpecParser::parseThread(LibraryEntry &entry,
                                    const std::string &clause,
                                    LibThread::Does does) {
  if (entry.thread)
    return fail("a row does one thing with a lock or a thread");
  if (!expect('(', "after '" + clause + "'"))
    return false;
  const auto argument = namedArgument(entry);
  if (!argument)
    return false;
  entry.thread = LibThread{.does = does, .argument = *argument};
  if ((does == LibThread::Does::Locks || does == LibThread::Does::TryLocks) &&
      accept(',')) {
    if (word() != "shared")
      return fail("expected 'shared'");
    entry.thread->shared = true;
  }
  if (does == LibThread::Does::Joins && accept(',')) {
    const auto result = namedArgument(entry);
    if (!result)
      return false;
    entry.thread->result = result;
  }
  return expect(')', "after '" + clause + "(…'");
}

bool LibrarySpecParser::parseClause(LibraryEntry &entry,
                                    const std::string &clause) {
  if (clause == "wide") {
    if (entry.wide)
      return fail("duplicate clause 'wide'");
    entry.wide = true;
    return true;
  }
  if (clause == "spawns" || clause == "unshared" || clause == "handler" ||
      clause == "alone") {
    bool *chosen = &entry.handler;
    if (clause == "alone")
      chosen = &entry.alone;
    else if (clause == "spawns")
      chosen = &entry.spawns;
    else if (clause == "unshared")
      chosen = &entry.unshared;
    bool &flag = *chosen;
    if (flag)
      return fail("duplicate clause '" + clause + "'");
    flag = true;
    if (entry.unshared && clause == "unshared" && accept('(')) {
      do {
        const auto part = name("the name of what is used instead");
        if (!part)
          return false;
        entry.unsharedForm += (entry.unsharedForm.empty() ? "" : "::") + *part;
      } while (accept("::"));
      return expect(')', "after 'unshared(NAME'");
    }
    return clause != "spawns" || parseSpawn(entry);
  }
  if (const std::optional<LibThread::Does> does = threadClause(clause))
    return parseThread(entry, clause, *does);
  if (clause == "exits" || clause == "unwinds") {
    if (entry.exits || entry.unwinds)
      return fail("a row has at most one of 'exits' and 'unwinds'");
    (clause == "exits" ? entry.exits : entry.unwinds) = true;
    return true;
  }
  if (clause == "disjoint") {
    if (!expect('(', "after 'disjoint'"))
      return false;
    auto first = index("an argument index");
    if (!first || !expect(',', "in 'disjoint'"))
      return false;
    auto second = index("an argument index");
    if (!second || !expect(',', "in 'disjoint'"))
      return false;
    auto length = term("disjoint");
    if (!length || !expect(')', "after 'disjoint(…'"))
      return false;
    entry.disjoint.push_back(LibDisjoint{
        .first = *first, .second = *second, .length = std::move(*length)});
    return true;
  }
  if (clause == "printf" || clause == "scanf") {
    if (entry.format)
      return fail("a row has at most one format clause");
    if (!expect('(', "after '" + clause + "'"))
      return false;
    auto format = index("the format's index");
    if (!format || !expect(',', "in '" + clause + "'"))
      return false;
    auto first = index("the first argument's index");
    if (!first || !expect(')', "after '" + clause + "(…'"))
      return false;
    entry.format =
        LibFormat{.kind = clause == "printf" ? LibFormat::Kind::Printf
                                             : LibFormat::Kind::Scanf,
                  .format = *format,
                  .first = *first,
                  .vaList = !entry.variadic};
    return true;
  }
  if (clause == "typed") {
    if (entry.typed)
      return fail("duplicate clause 'typed'");
    if (!expect('(', "after 'typed'"))
      return false;
    auto entryPoint = name("a typed entry point");
    if (!entryPoint || !expect(',', "in 'typed'"))
      return false;
    if (*entryPoint != "take" && *entryPoint != "calloc_typed" &&
        *entryPoint != "realloc_typed" && *entryPoint != "strdup_typed" &&
        *entryPoint != "strndup_typed" && *entryPoint != "give")
      return fail("'typed' names take, calloc_typed, realloc_typed, "
                  "strdup_typed, strndup_typed or give");
    // RFC 0055 §7: a typed release takes the block its first argument
    // releases; an allocation gives an owner.
    if (*entryPoint == "give"
            ? entry.params.empty() ||
                  entry.params.front().effect != LibraryParam::Effect::Release
            : !entry.owned)
      return fail(*entryPoint == "give"
                      ? "'typed(give, …)' needs a released first argument"
                      : "'typed' needs a 'ptr:owned' result");
    auto flags = index("the flags");
    if (!flags || !expect(')', "after 'typed(…'"))
      return false;
    entry.typed = LibWrapper{.name = std::move(*entryPoint)};
    entry.typedFlags = *flags;
    return true;
  }
  if (clause == "wrapper") {
    if (entry.wrapper)
      return fail("duplicate clause 'wrapper'");
    if (!expect('(', "after 'wrapper'"))
      return false;
    auto wrapped = name("a wrapper name");
    if (!wrapped)
      return false;
    bool limit = false;
    if (accept(',')) {
      if (!accept("limit"))
        return fail("expected 'limit' after the wrapper name's ','");
      limit = true;
    }
    if (!expect(')', "after the wrapper name"))
      return false;
    entry.wrapper = LibWrapper{.name = std::move(*wrapped), .limit = limit};
    return true;
  }
  if (clause == "requests")
    return parseRequests(entry);
  if (clause == "fills") {
    if (entry.fills)
      return fail("duplicate clause 'fills'");
    entry.fills = parenthesisedTerm("fills");
    return entry.fills.has_value();
  }
  if (clause == "permutes") {
    if (entry.permutes)
      return fail("duplicate clause 'permutes'");
    entry.permutes = parenthesisedTerm("permutes");
    return entry.permutes.has_value();
  }
  if (clause == "copies") {
    if (entry.copies)
      return fail("duplicate clause 'copies'");
    const std::optional<LibTerm> from = parenthesisedTerm("copies");
    if (!from)
      return false;
    if (from->kind != LibTerm::Kind::Argument)
      return fail("'copies' names an argument");
    entry.copies = from->arg;
    return true;
  }
  if (clause == "chk") {
    if (!expect('(', "after 'chk'"))
      return false;
    auto alias = name("an alias name");
    if (!alias || !expect(':', "after the alias name"))
      return false;
    LibraryChk chk{.name = std::move(*alias)};
    do {
      if (accept("size")) {
        if (chk.sizeArgument >= 0)
          return fail("an alias has at most one 'size' argument");
        chk.sizeArgument = static_cast<int>(chk.argumentOf.size());
        chk.argumentOf.push_back(-1);
      } else if (accept('_')) {
        chk.argumentOf.push_back(-1);
      } else {
        auto row = index("a row argument index, '_' or 'size'");
        if (!row)
          return false;
        if (*row > 127)
          return fail("alias argument index out of range");
        chk.argumentOf.push_back(static_cast<std::int8_t>(*row));
      }
    } while (accept(','));
    if (!expect(')', "after the alias's arguments"))
      return false;
    entry.chk.push_back(std::move(chk));
    return true;
  }
  return fail("unknown clause '" + clause + "'");
}

bool LibrarySpecParser::validateTerm(const LibraryEntry &entry,
                                     const LibTerm &value,
                                     std::string_view where) {
  if ((value.kind == LibTerm::Kind::Argument ||
       value.kind == LibTerm::Kind::StringLength ||
       value.kind == LibTerm::Kind::Pointee ||
       value.kind == LibTerm::Kind::Distance) &&
      value.arg >= entry.params.size())
    return fail("argument a" + std::to_string(value.arg) + " of " +
                std::string(where) + " is past the row's parameters");
  // RFC 0057 §4.2: `*aN` reads an integer of the width `bytes(W)` gives.
  if (value.kind == LibTerm::Kind::Pointee) {
    const LibraryParam &pointer = entry.params[value.arg];
    const bool readable = pointer.type == LibraryParam::Type::Pointer &&
                          (pointer.access == LibraryParam::Access::Read ||
                           pointer.access == LibraryParam::Access::ReadWrite);
    const bool width =
        pointer.bytes && pointer.bytes->kind == LibTerm::Kind::Constant &&
        (pointer.bytes->value == 1 || pointer.bytes->value == 2 ||
         pointer.bytes->value == 4 || pointer.bytes->value == 8);
    if (!readable || !width)
      return fail("*a" + std::to_string(value.arg) + " of " +
                  std::string(where) +
                  " needs a read pointer with 'bytes(1)', 'bytes(2)', "
                  "'bytes(4)' or 'bytes(8)'");
  }
  // RFC 0057 amendment 4: a difference of two pointer arguments.
  if (value.kind == LibTerm::Kind::Distance) {
    const auto start = static_cast<std::uint64_t>(value.value);
    if (start >= entry.params.size())
      return fail("argument a" + std::to_string(start) + " of " +
                  std::string(where) + " is past the row's parameters");
    if (entry.params[value.arg].type != LibraryParam::Type::Pointer ||
        entry.params[start].type != LibraryParam::Type::Pointer)
      return fail("a" + std::to_string(value.arg) + "-a" +
                  std::to_string(start) + " of " + std::string(where) +
                  " names a non-pointer");
  }
  if (value.kind == LibTerm::Kind::StringLength &&
      entry.params[value.arg].type != LibraryParam::Type::Pointer)
    return fail("strlen(a" + std::to_string(value.arg) + ") of " +
                std::string(where) + " names a non-pointer");
  return std::ranges::all_of(value.operands, [&](const LibTerm &operand) {
    return validateTerm(entry, operand, where);
  });
}

bool LibrarySpecParser::validateEntry(const LibraryEntry &entry) {
  for (std::size_t i = 0; i < entry.params.size(); ++i) {
    const LibraryParam &param = entry.params[i];
    const std::string where = "parameter " + std::to_string(i);
    for (const std::optional<LibTerm> *value :
         {&param.bytes, &param.count, &param.zeroTerm, &param.scan})
      if (*value && !validateTerm(entry, **value, where))
        return false;
    if (param.count && !entry.wide)
      return fail("'count' needs a wide row");
  }
  if (entry.value && !validateTerm(entry, *entry.value, "the result"))
    return false;
  if (entry.resultBytes &&
      !validateTerm(entry, *entry.resultBytes, "the result"))
    return false;
  for (const std::optional<std::uint8_t> &names :
       {entry.resultOf, entry.resultOver})
    if (names && (*names >= entry.params.size() ||
                  entry.params[*names].type != LibraryParam::Type::Pointer))
      return fail((entry.resultOver ? "'ptr:over(a" : "'ptr:of(a") +
                  std::to_string(*names) + ")' names no pointer parameter");
  for (const LibraryParam &param : entry.params)
    if (param.into &&
        ((param.access != LibraryParam::Access::Write &&
          param.access != LibraryParam::Access::ReadWrite) ||
         *param.into >= entry.params.size() ||
         entry.params[*param.into].type != LibraryParam::Type::Pointer))
      return fail("'into(a" + std::to_string(*param.into) +
                  ")' needs a written parameter and names a pointer one");
  if (entry.fills && !validateTerm(entry, *entry.fills, "'fills'"))
    return false;
  if (entry.permutes && !validateTerm(entry, *entry.permutes, "'permutes'"))
    return false;
  if (entry.copies &&
      (*entry.copies >= entry.params.size() ||
       entry.params[*entry.copies].type != LibraryParam::Type::Pointer ||
       entry.params[*entry.copies].access != LibraryParam::Access::Read))
    return fail("'copies(a" + std::to_string(*entry.copies) +
                ")' names no pointer the call reads through");
  if ((entry.fills || entry.permutes || entry.copies) &&
      std::ranges::none_of(entry.params, [](const LibraryParam &param) {
        return param.type == LibraryParam::Type::Pointer &&
               (param.access == LibraryParam::Access::Write ||
                param.access == LibraryParam::Access::ReadWrite);
      })) {
    std::string clause = "'copies'";
    if (entry.fills)
      clause = "'fills'";
    else if (entry.permutes)
      clause = "'permutes'";
    return fail(clause + " needs a written argument");
  }
  for (const LibDisjoint &disjoint : entry.disjoint)
    if (disjoint.first >= entry.params.size() ||
        disjoint.second >= entry.params.size() ||
        !validateTerm(entry, disjoint.length, "'disjoint'"))
      return fail("'disjoint' names an argument past the row's parameters");
  if (entry.format &&
      (entry.format->format >= entry.params.size() ||
       (!entry.variadic && entry.format->first >= entry.params.size())))
    return fail("the format clause names an argument past the parameters");
  // A scan ends where the result says (RFC 0038 §2), and a wrapper checks
  // its arguments itself.
  if (std::ranges::any_of(entry.params, [](const LibraryParam &param) {
        return param.scan.has_value();
      })) {
    if (entry.result == LibraryEntry::Result::Void)
      return fail("'scan' needs a result");
    if (entry.wrapper)
      return fail("'scan' excludes 'wrapper'");
  }
  // The runtime's wrapper is the row's own: a row that redirects to
  // another's would check that row's arguments. RFC 0040 §5.5: a release's
  // is its name and `_at`.
  const bool releases =
      std::ranges::any_of(entry.params, [](const LibraryParam &param) {
        return param.effect == LibraryParam::Effect::Release ||
               param.effect == LibraryParam::Effect::Realloc;
      });
  if (entry.wrapper && entry.wrapper->name != entry.name &&
      !(releases && entry.wrapper->name == entry.name + "_at") &&
      !entry.name.starts_with("_Z"))
    return fail("'wrapper(" + entry.wrapper->name + ")' must name the row");
  for (const LibraryChk &chk : entry.chk)
    for (const std::int8_t row : chk.argumentOf)
      if (row >= 0 && !entry.variadic &&
          std::cmp_greater_equal(row, entry.params.size()))
        return fail("alias '" + chk.name +
                    "' names an argument past the row's parameters");
  return true;
}

/// RFC 0044 §2, §5, RFC 0046 §1: `class NAME : erased;`, `class NAME :
/// resets(f, g);` and the other class clauses, NAME qualified with `::`;
/// `function NAME : spawns;`, `: fresh`, `: makes`, `: reads`, `: moves`,
/// `: writes`, `: fills`, `: locks`, `: reaches`, `: swaps` and `: keeps`.
bool LibrarySpecParser::parseClass(bool function) {
  std::string qualified;
  do {
    auto part = name(function ? "a function name" : "a class name");
    if (!part)
      return false;
    qualified += (qualified.empty() ? "" : "::") + *part;
  } while (accept("::"));
  entryName = qualified;
  if (!expect(':', "after the name"))
    return false;
  do {
    std::string clause = word();
    if (function) {
      if (clause != "spawns" && clause != "fresh" && clause != "makes" &&
          clause != "reads" && clause != "moves" && clause != "writes" &&
          clause != "fills" && clause != "locks" && clause != "reaches" &&
          clause != "swaps" && clause != "keeps" && clause != "compares" &&
          clause != "adopts" && clause != "signal-safe" &&
          clause != "searches" && clause != "starts" && clause != "ends" &&
          clause != "walks" && clause != "counts" && clause != "halves" &&
          clause != "least" && clause != "part" && clause != "parts" &&
          clause != "invokes" && clause != "refills" && clause != "steps" &&
          clause != "backward" && clause != "replaces" && clause != "answers")
        return fail(
            "expected 'spawns', 'fresh', 'makes', 'reads', 'moves', "
            "'writes', 'fills', 'locks', 'reaches', 'swaps', 'keeps', "
            "'compares', 'adopts', 'signal-safe', 'searches', "
            "'starts', 'ends', 'walks', 'counts', 'halves', 'least', 'part', "
            "'parts', 'invokes', 'refills', 'steps', 'backward', "
            "'replaces' or 'answers'");
      spec.functions.emplace(qualified, clause);
    } else if (clause == "erased" || clause == "shared" || clause == "thread" ||
               clause == "lock" || clause == "reenters" ||
               clause == "shareable" || clause == "unsynchronized" ||
               clause == "spawns" || clause == "checked" ||
               clause == "inserts" || clause == "caches" ||
               clause == "flattens" || clause == "apart" ||
               clause == "nullable" || clause == "empties" ||
               clause == "deferred" || clause == "consumes" ||
               clause == "cut" || clause == "values" || clause == "texts" ||
               clause == "formats" || clause == "context" ||
               clause == "alternatives" || clause == "coroutine" ||
               clause == "decays" || clause == "heap" || clause == "indexes" ||
               clause == "unhardened" || clause == "positions") {
      spec.traits.emplace(qualified, clause);
    } else if (clause == "guard") {
      spec.traits.emplace(qualified, clause);
      if (accept('(')) {
        if (word() != "shared" || !expect(')', "after 'guard(shared'"))
          return fail("expected 'guard(shared)'");
        spec.traits.emplace(qualified, "guard(shared)");
      }
    } else if (clause == "counts") {
      // RFC 0047 §1.1: `counts(data, size)`: what `data` returns has as many
      // elements as `size` returns.
      auto pointer = expect('(', "after 'counts'")
                         ? name("a member function's name")
                         : std::nullopt;
      auto count = pointer && expect(',', "after the pointer's member")
                       ? name("a member function's name")
                       : std::nullopt;
      if (!count || !expect(')', "after the count's member"))
        return false;
      spec.counts.emplace(std::pair(qualified, *pointer), *count);
    } else if (clause == "counted" || clause == "ended") {
      // RFC 0047 §1.3: `counted(member, i, j)`: argument i of `member` (the
      // class's name for a constructor) points to as many elements as
      // argument j says, or up to argument j.
      auto member = expect('(', "after '" + clause + "'")
                        ? name("a member function's name")
                        : std::nullopt;
      auto pointer = member && expect(',', "after the member")
                         ? index("an argument's index")
                         : std::nullopt;
      auto count = pointer && expect(',', "after the pointer's index")
                       ? index("an argument's index")
                       : std::nullopt;
      if (!count || !expect(')', "after the indices"))
        return false;
      spec.bounds.emplace(std::pair(qualified, *member),
                          ArgumentBound{.pointer = *pointer,
                                        .count = *count,
                                        .ended = clause == "ended"});
    } else if (clause == "resets" || clause == "joins" ||
               clause == "detaches" || clause == "locks" || clause == "makes" ||
               clause == "moves" || clause == "takes" || clause == "strings" ||
               clause == "adds" || clause == "rehashes" || clause == "holds" ||
               clause == "reorders" || clause == "finishes" ||
               clause == "searches" || clause == "starts" || clause == "ends" ||
               clause == "rstarts" || clause == "rends" || clause == "places" ||
               clause == "puts" || clause == "keyed" || clause == "removes" ||
               clause == "cuts" || clause == "nonempty" ||
               clause == "unchecked" || clause == "elements" ||
               clause == "heads" || clause == "tails" || clause == "first" ||
               clause == "last" || clause == "extent" || clause == "element") {
      if (!expect('(', "after '" + clause + "'"))
        return false;
      do {
        auto member = name("a member function's name");
        if (!member)
          return false;
        if (*member == "operator") {
          if (!expect('[', "after 'operator'") ||
              !expect(']', "after 'operator['"))
            return false;
          *member += "[]";
        }
        spec.members.emplace(qualified, clause, std::move(*member));
      } while (accept(','));
      if (!expect(')', "after the member functions"))
        return false;
    } else {
      return fail(
          "expected 'erased', 'shared', 'thread', 'lock', 'reenters', 'guard', "
          "'shareable', 'checked', 'inserts', 'caches', 'flattens', 'apart', "
          "'nullable', 'deferred', 'consumes', 'cut', 'values', 'texts', "
          "'formats', 'context', 'alternatives', 'coroutine', 'decays', "
          "'heap', "
          "'resets(...)', 'joins(...)', 'detaches(...)', 'locks(...)', "
          "'makes(...)', 'moves(...)', 'takes(...)', 'counts(...)', "
          "'counted(...)', 'ended(...)', 'strings(...)', 'adds(...)', "
          "'rehashes(...)', 'reorders(...)', 'holds(...)', 'searches(...)', "
          "'starts(...)', "
          "'ends(...)', 'rstarts(...)', 'rends(...)', 'places(...)', "
          "'puts(...)', 'keyed(...)', 'removes(...)', 'heads(...)' or "
          "'tails(...)'");
    }
  } while (accept(','));
  if (!expect(';', "at the end of the entry") || !atEnd())
    return fail("unexpected text after the entry");
  entryName.clear();
  return true;
}

bool LibrarySpecParser::parseEntry() {
  LibraryEntry entry;
  entry.line = line->lines.empty() ? 0 : line->lines.front();
  auto rowName = name("a function name");
  if (!rowName)
    return false;
  if ((*rowName == "class" || *rowName == "function") && !accept('('))
    return parseClass(*rowName == "function");
  // RFC 0057 §3.4: `global NAME : handle;` and the other kinds, the table's
  // contract for a global of the C library through which a pointer
  // crosses.
  if (*rowName == "global" && !accept('(')) {
    auto global = name("a global's name");
    if (!global || !expect(':', "after the name"))
      return false;
    entryName = *global;
    const std::string kind = word();
    if (kind != "handle" && kind != "str" && kind != "strings" &&
        kind != "object")
      return fail("expected 'handle', 'str', 'strings' or 'object'");
    if (!spec.globals.emplace(*global, kind).second)
      return fail("two rows for the global");
    if (!expect(';', "at the end of the entry") || !atEnd())
      return fail("unexpected text after the entry");
    entryName.clear();
    return true;
  }
  // RFC 0067 §1: `type NAME : lock;` and the other kinds, for a type of the C
  // library that a program names by a typedef.
  if (*rowName == "type" && !accept('(')) {
    auto type = name("a type's name");
    if (!type || !expect(':', "after the name"))
      return false;
    entryName = *type;
    const std::string kind = word();
    if (kind != "lock" && kind != "shareable" && kind != "thread")
      return fail("expected 'lock', 'shareable' or 'thread'");
    if (!spec.types.emplace(*type, kind).second)
      return fail("two rows for the type");
    if (!expect(';', "at the end of the entry") || !atEnd())
      return fail("unexpected text after the entry");
    entryName.clear();
    return true;
  }
  entry.name = *rowName;
  entryName = entry.name;
  if (!expect('(', "after the function name"))
    return false;
  if (!accept(')')) {
    do {
      if (accept("...")) {
        entry.variadic = true;
        break;
      }
      auto param = parseParam();
      if (!param)
        return false;
      entry.params.push_back(std::move(*param));
    } while (accept(','));
    if (!expect(')', "after the parameters"))
      return false;
  }
  if (!accept("->"))
    return fail("expected '->' after the parameters");
  if (!parseResult(entry))
    return false;
  while (!accept(';')) {
    if (atEnd())
      return fail("expected ';' at the end of the entry");
    const std::string clause = word();
    if (clause.empty())
      return fail("expected a clause or ';'");
    if (!parseClause(entry, clause))
      return false;
  }
  if (!atEnd())
    return fail("unexpected text after ';'");
  if (!validateEntry(entry))
    return false;
  spec.byName[entry.name].push_back(spec.rows.size());
  spec.rows.push_back(std::move(entry));
  entryName.clear();
  return true;
}

bool LibrarySpecParser::parse(std::string_view text) {
  const std::vector<LogicalLine> lines = logicalLines(text);
  for (const LogicalLine &logical : lines) {
    line = &logical;
    pos = 0;
    if (atEnd())
      continue;
    if (!parseEntry())
      return false;
  }
  line = nullptr;
  for (std::size_t row = 0; row < spec.rows.size(); ++row)
    for (std::size_t alias = 0; alias < spec.rows[row].chk.size(); ++alias) {
      const std::string &name = spec.rows[row].chk[alias].name;
      if (spec.byName.contains(name) || spec.byAlias.contains(name)) {
        entryName = spec.rows[row].name;
        return fail("alias '" + name + "' is already a row or an alias");
      }
      spec.byAlias.emplace(name, std::make_pair(row, alias));
    }
  return true;
}

//===----------------------------------------------------------------------===//
// LibrarySpec
//===----------------------------------------------------------------------===//

std::optional<LibrarySpec> LibrarySpec::parse(std::string_view text,
                                              std::string &error) {
  LibrarySpec spec;
  LibrarySpecParser parser(spec);
  if (!parser.parse(text)) {
    error = parser.error();
    return std::nullopt;
  }
  return spec;
}

bool LibrarySpec::classIs(std::string_view qualified,
                          std::string_view trait) const {
  return traits.contains(std::pair(std::string(qualified), std::string(trait)));
}

bool LibrarySpec::classMember(std::string_view qualified,
                              std::string_view clause,
                              std::string_view member) const {
  return members.contains(std::tuple(std::string(qualified),
                                     std::string(clause), std::string(member)));
}

std::optional<std::string> LibrarySpec::countOf(std::string_view qualified,
                                                std::string_view member) const {
  const auto found =
      counts.find(std::pair(std::string(qualified), std::string(member)));
  if (found == counts.end())
    return std::nullopt;
  return found->second;
}

std::vector<ArgumentBound>
LibrarySpec::argumentBounds(std::string_view qualified,
                            std::string_view member) const {
  std::vector<ArgumentBound> found;
  const auto [first, last] = bounds.equal_range(
      std::pair(std::string(qualified), std::string(member)));
  for (auto it = first; it != last; ++it)
    found.push_back(it->second);
  return found;
}

bool LibrarySpec::functionIs(std::string_view qualified,
                             std::string_view trait) const {
  return functions.contains(
      std::pair(std::string(qualified), std::string(trait)));
}

std::optional<std::string_view>
LibrarySpec::global(std::string_view name) const {
  const auto found = globals.find(name);
  if (found == globals.end())
    return std::nullopt;
  return found->second;
}

std::optional<std::string_view> LibrarySpec::type(std::string_view name) const {
  const auto found = types.find(name);
  if (found == types.end())
    return std::nullopt;
  return found->second;
}

const LibraryEntry *LibrarySpec::find(std::string_view name) const {
  const auto found = byName.find(name);
  return found == byName.end() ? nullptr : &rows[found->second.front()];
}

/// Whether a call of `arguments` arguments fits `entry`.
static bool fits(const LibraryEntry &entry, unsigned arguments) {
  return entry.variadic ? arguments >= entry.params.size()
                        : arguments == entry.params.size();
}

std::optional<LibraryMatch>
LibrarySpec::lookup(std::string_view callee,
                    std::optional<unsigned> arguments) const {
  for (const bool builtin : {false, true}) {
    std::string_view name = callee;
    if (builtin) {
      if (!name.starts_with("__builtin_"))
        break;
      name.remove_prefix(sizeof("__builtin_") - 1);
    }
    if (const auto found = byAlias.find(name); found != byAlias.end()) {
      const LibraryEntry &entry = rows[found->second.first];
      return LibraryMatch{.entry = &entry,
                          .alias = &entry.chk[found->second.second]};
    }
    const auto named = byName.find(name);
    if (named == byName.end())
      continue;
    if (arguments)
      for (const std::size_t row : named->second)
        if (fits(rows[row], *arguments))
          return LibraryMatch{.entry = &rows[row]};
    return LibraryMatch{.entry = &rows[named->second.front()]};
  }
  return std::nullopt;
}

// The table text, as `LibrarySpecTextData` / `LibrarySpecTextSize`; generated
// from LibrarySpec.txt by lib/Core/CMakeLists.txt.
#include "LibrarySpecText.inc"

std::string_view LibrarySpec::shippedText() {
  return {LibrarySpecTextData, LibrarySpecTextSize};
}

const LibrarySpec &LibrarySpec::shipped() {
  static const LibrarySpec Shipped = [] {
    std::string error;
    return parse(shippedText(), error).value_or(LibrarySpec{});
  }();
  return Shipped;
}

} // namespace weavec::core

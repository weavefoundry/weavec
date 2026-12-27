//===- Symbolizer.cpp - weavec symbolize ----------------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0040 §4.2, §4.4. Without an operand, `weavec-cc --weavec-symbolize`
// reads `CODE <module> <address>` lines and answers each as llvm-symbolizer
// does (a function line and a `file:line:column` line per frame, inlined
// calls first, then a blank line), from the module's line tables through
// LLVM's Symbolize library: the runtime's symbolizer on Linux. With a log's
// path it rewrites the report frames the runtime could only name by module
// and offset, `#<n> <pc> in <function> (<module>+<offset>)`, on a machine
// with the same binaries; and the frames of a JSON report that have no file.
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/Driver.h"

#include "llvm/ADT/StringExtras.h"
#include "llvm/DebugInfo/Symbolize/Symbolize.h"
#include "llvm/Object/MachO.h"
#include "llvm/Object/ObjectFile.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Regex.h"
#include "llvm/Support/raw_ostream.h"

#include <iostream>
#include <map>
#include <string>

namespace weavec::frontend {

using llvm::symbolize::LLVMSymbolizer;

/// A Mach-O module's offsets are from its header; its addresses start at
/// its `__TEXT` segment's.
static std::uint64_t textBase(const std::string &module) {
  auto binary = llvm::object::ObjectFile::createObjectFile(module);
  if (!binary) {
    llvm::consumeError(binary.takeError());
    return 0;
  }
  const auto *macho =
      llvm::dyn_cast<llvm::object::MachOObjectFile>(binary->getBinary());
  if (macho == nullptr)
    return 0;
  for (const auto &command : macho->load_commands())
    if (command.C.cmd == llvm::MachO::LC_SEGMENT_64) {
      const llvm::MachO::segment_command_64 segment =
          macho->getSegment64LoadCommand(command);
      if (llvm::StringRef(segment.segname) == "__TEXT")
        return segment.vmaddr;
    }
  return 0;
}

/// The place of an address with no line table, as llvm-symbolizer says it.
static constexpr const char *Nowhere = "??:0:0";

/// The frames of `address` in `module`, innermost first: each a function
/// and a location, `??` when unknown. (Clang's trap messages are frames of a
/// function of their own, whose name is a text of any number of lines, where
/// the protocol has one for each name.)
static std::vector<std::pair<std::string, std::string>>
frames(LLVMSymbolizer &symbolizer, const std::string &module,
       std::uint64_t address) {
  std::vector<std::pair<std::string, std::string>> out;
  auto inlined = symbolizer.symbolizeInlinedCode(
      module, {.Address = address,
               .SectionIndex = llvm::object::SectionedAddress::UndefSection});
  if (inlined) {
    for (std::uint32_t i = 0; i < inlined->getNumberOfFrames(); ++i) {
      const llvm::DILineInfo &frame = inlined->getFrame(i);
      std::string function = frame.FunctionName;
      if (llvm::StringRef(function).starts_with("__clang_trap_msg"))
        continue;
      if (function == llvm::DILineInfo::BadString)
        function = "??";
      std::string where = frame.FileName == llvm::DILineInfo::BadString
                              ? std::string(Nowhere)
                              : frame.FileName + ":" +
                                    std::to_string(frame.Line) + ":" +
                                    std::to_string(frame.Column);
      out.emplace_back(std::move(function), std::move(where));
    }
  } else {
    llvm::consumeError(inlined.takeError());
  }
  if (out.empty())
    out.emplace_back("??", Nowhere);
  return out;
}

static LLVMSymbolizer::Options symbolizerOptions() {
  LLVMSymbolizer::Options options;
  options.Demangle = true;
  options.UseSymbolTable = true;
  options.RelativeAddresses = false;
  return options;
}

/// The protocol: `CODE <module> <address>`, the module quoted when it has
/// spaces.
static int answer() {
  LLVMSymbolizer symbolizer(symbolizerOptions());
  std::string line;
  while (std::getline(std::cin, line)) {
    llvm::StringRef rest = llvm::StringRef(line).trim();
    std::string module;
    if (!rest.consume_front("CODE "))
      continue;
    rest = rest.ltrim();
    if (rest.consume_front("\"")) {
      const std::size_t end = rest.find('"');
      module = rest.substr(0, end).str();
      rest = end == llvm::StringRef::npos ? "" : rest.substr(end + 1);
    } else {
      const std::size_t end = rest.find(' ');
      module = rest.substr(0, end).str();
      rest = end == llvm::StringRef::npos ? "" : rest.substr(end);
    }
    std::uint64_t address = 0;
    if (rest.trim().getAsInteger(0, address))
      address = 0;
    for (const auto &[function, where] : frames(symbolizer, module, address))
      llvm::outs() << function << '\n' << where << '\n';
    llvm::outs() << '\n';
    llvm::outs().flush();
  }
  return 0;
}

/// The program's own name in `name`, as the runtime writes it (`ownName` in
/// runtime/weavec_report.c): without the suffix of a safe function's body.
static std::string ownName(llvm::StringRef name) {
  for (const llvm::StringRef suffix :
       {" (.weavec.", " [clone .weavec]", ".weavec."})
    if (const std::size_t at = name.find(suffix); at != llvm::StringRef::npos)
      return name.take_front(at).str();
  return name.str();
}

namespace {
/// Names the frames of a saved report.
class Rewriter {
public:
  using Named = std::vector<std::pair<std::string, std::string>>;

  /// The functions and places at `offset` in `module`: only a function, with
  /// the place `Nowhere`, where it has symbols and no line table; none where
  /// it has neither.
  Named at(const std::string &module, std::uint64_t offset) {
    const auto [base, added] = bases.try_emplace(module, 0);
    if (added) {
      // (Said once: a log from another machine names its system's libraries
      // too.)
      if (!llvm::sys::fs::exists(module))
        llvm::errs() << "weavec: warning: no '" << module
                     << "' here to name its frames from\n";
      base->second = textBase(module);
    }
    Named found = frames(symbolizer, module, base->second + offset);
    if (found.front() == std::pair<std::string, std::string>("??", Nowhere))
      found.clear();
    for (auto &[function, where] : found)
      function = ownName(function);
    return found;
  }

  /// `line`, one line of a log, with the frames of its JSON report that have
  /// no file named. The rest of the line, and the order of its members, stay
  /// as they are.
  std::string json(llvm::StringRef line) {
    static constexpr llvm::StringLiteral Start = "{\"pc\":";
    std::string out;
    while (true) {
      const std::size_t start = line.find(Start);
      if (start == llvm::StringRef::npos)
        return out + line.str();
      out += line.take_front(start);
      line = line.drop_front(start);
      const llvm::StringRef text = line.take_front(objectEnd(line));
      line = line.drop_front(text.size());
      out += frame(text);
    }
  }

private:
  /// Where the JSON object `text` starts with ends: a frame has strings,
  /// numbers and no other object.
  static std::size_t objectEnd(llvm::StringRef text) {
    bool quoted = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (quoted && text[i] == '\\')
        ++i;
      else if (text[i] == '"')
        quoted = !quoted;
      else if (!quoted && text[i] == '}')
        return i + 1;
    }
    return text.size();
  }

  /// The frame `text` holds, or as many as were inlined there.
  std::string frame(llvm::StringRef text) {
    auto value = llvm::json::parse(text);
    if (!value) {
      llvm::consumeError(value.takeError());
      return text.str();
    }
    const llvm::json::Object &object = *value->getAsObject();
    const auto module = object.getString("module");
    const auto offset = object.getString("offset");
    std::uint64_t at = 0;
    if (object.getString("file") || !module || !offset ||
        offset->getAsInteger(0, at))
      return text.str();
    const Named found = this->at(module->str(), at);
    if (found.empty())
      return text.str();
    std::string out;
    llvm::raw_string_ostream stream(out);
    for (std::size_t i = 0; i < found.size(); ++i) {
      const auto &[function, where] = found[i];
      const auto [rest, column] = llvm::StringRef(where).rsplit(':');
      const auto [file, row] = rest.rsplit(':');
      stream << (i == 0 ? "" : ",") << "{\"pc\":" << quote(object, "pc")
             << ",\"module\":" << quote(object, "module")
             << ",\"offset\":" << quote(object, "offset")
             << ",\"function\":" << llvm::json::Value(function) << ",\"file\":"
             << (where == Nowhere ? llvm::json::Value(nullptr)
                                  : llvm::json::Value(file))
             << ",\"line\":" << row << ",\"column\":" << column
             << ",\"inlined\":" << (i + 1 < found.size() ? "true" : "false")
             << '}';
    }
    return out;
  }

  static llvm::json::Value quote(const llvm::json::Object &object,
                                 llvm::StringRef key) {
    const llvm::json::Value *value = object.get(key);
    return value != nullptr ? *value : llvm::json::Value(nullptr);
  }

  LLVMSymbolizer symbolizer{symbolizerOptions()};
  std::map<std::string, std::uint64_t> bases;
};
} // namespace

/// Rewrites a saved report's unnamed frames.
static int rewrite(llvm::StringRef path) {
  auto buffer = llvm::MemoryBuffer::getFileOrSTDIN(path, /*IsText=*/true);
  if (!buffer) {
    llvm::errs() << "weavec-cc: error: cannot read '" << path
                 << "': " << buffer.getError().message() << '\n';
    return 1;
  }
  Rewriter names;
  const llvm::Regex frame(
      R"(^( +#[0-9]+ 0x[0-9a-f]+ in )[^ ]+ \((.+)\+0x([0-9a-f]+)\)$)");
  // (The runtime may know a function's name: `at(int const*, int)`.)
  const llvm::Regex named(
      R"(^( +#[0-9]+ 0x[0-9a-f]+ in ).+ \((.+)\+0x([0-9a-f]+)\)$)");
  llvm::SmallVector<llvm::StringRef, 0> lines;
  (*buffer)->getBuffer().split(lines, '\n');
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const llvm::StringRef text = lines[i];
    llvm::SmallVector<llvm::StringRef, 4> parts;
    std::uint64_t offset = 0;
    if ((frame.match(text, &parts) || named.match(text, &parts)) &&
        !parts[3].getAsInteger(16, offset)) {
      if (const auto found = names.at(parts[2].str(), offset); !found.empty()) {
        for (const auto &[function, where] : found)
          if (where == Nowhere)
            llvm::outs() << parts[1] << function << " (" << parts[2] << "+0x"
                         << parts[3] << ")\n";
          else
            llvm::outs() << parts[1] << function << ' ' << where << '\n';
        continue;
      }
    }
    llvm::outs() << names.json(text);
    if (i + 1 < lines.size())
      llvm::outs() << '\n';
  }
  return 0;
}

int runSymbolizer(llvm::ArrayRef<const char *> operands) {
  if (operands.empty())
    return answer();
  int status = 0;
  for (const char *operand : operands)
    if (rewrite(operand) != 0)
      status = 1;
  return status;
}

} // namespace weavec::frontend

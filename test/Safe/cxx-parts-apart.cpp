// RFC 0053 amendment 111: what a program's own classes show. A member that
// holds no view is no part of what a reference member beside it refers to; an
// accessor that returns a member or its argument points into those two; an
// iterator of a list may be found by a member function and kept; a deleter that
// a smart pointer is made with is copied into it.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <cstdio>
#include <iterator>
#include <list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

class Text {
public:
  void skip();

private:
  std::string characters_;
};
struct Flags {
  bool list = false;
};
struct Command {
  Text &text;
  Flags print;
  std::string name;
  std::vector<int> lines;
};

void members(Command &command) {
  Text &text = command.text;
  Flags &print = command.print;
  std::vector<int> &lines = command.lines;
  int &first = lines[0];
  text.skip();
  print.list = true;
  first = 1;
  lines.push_back(2);
}
void changed(Command &command) {
  int &first = command.lines[0];
  command.lines.clear();
  first = 1; // expected-error {{'first' points into 'command.lines', which 'clear' may have changed}}
}

void readFile(std::vector<std::string> &lines, const std::string &name);
void change(std::string &text, const std::string &name);

class Editor {
public:
  void read(const std::string &name) { readFile(lines_, orDefault(name)); }
  void rename(const std::string &name) {
    change(name_, orDefault(name)); // expected-error {{'this->orDefault(name)' points into 'name_', which 'change' may change through 'this->name_'}}
  }
  void again() {
    readFile(lines_, orDefault(lines_[0])); // expected-error {{points into 'lines_', which 'readFile' may change through 'this->lines_'}}
  }
  void append(const std::string &name) {
    const std::string &added = orDefault(name);
    lines_.push_back(added);
  }
  void clear(std::string_view name) {
    const std::string_view kept = orView(name);
    lines_.clear();
    size_ = kept.size();
  }
  void clearName(std::string_view name) {
    const std::string_view kept = orView(name);
    name_.clear();
    size_ = kept.size(); // expected-error {{'kept' points into 'name_', which 'clear' may have changed}}
  }
  void first(const std::string &name) {
    const std::string &kept = orFirst(name);
    lines_.clear();
    name_ = kept; // expected-error {{'kept' points into 'lines_', which 'clear' may have changed}}
  }

private:
  const std::string &orDefault(const std::string &name) const {
    return name.empty() ? name_ : name;
  }
  std::string_view orView(std::string_view name) const {
    return name.empty() ? std::string_view(name_) : name;
  }
  const std::string &orFirst(const std::string &name) const {
    if (name.empty())
      return lines_[0];
    return name;
  }
  std::vector<std::string> lines_;
  std::string name_;
  std::size_t size_ = 0;
};

class Buffer {
public:
  Buffer() = default;
  Buffer(const Buffer &) = delete;
  Buffer &operator=(const Buffer &) = delete;
  std::list<std::string>::iterator seek();
  std::vector<std::string>::iterator row();
  void mark() { last_ = seek(); }
  void markRow() {
    row_ = row(); // expected-error {{'this->row_' would point into 'this object', a part of the same object}}
  }

private:
  std::list<std::string> lines_;
  std::list<std::string>::iterator last_ = lines_.end();
  std::vector<std::string> rows_;
  std::vector<std::string>::iterator row_;
};

struct Closer {
  int *status;
  void operator()(std::FILE *file) const { *status = std::fclose(file); }
};
class Output {
public:
  Output(const std::string &name, int &status WEAVEC_LIFETIMEBOUND)
      : file_(std::unique_ptr<std::FILE, Closer>(
            std::fopen(name.c_str(), "w"), Closer{&status})) {}
  void put(char c) { std::fputc(c, file_.get()); }
  bool failed() const { return std::ferror(file_.get()) != 0; }
  void line() const {
    std::fputs("\n", file_.get()); // expected-error {{'this->file_' is 'const' here, and what it points to is written}}
  }

private:
  std::unique_ptr<std::FILE, Closer> file_;
};
int write() {
  int status = 0;
  {
    Output output("/dev/full", status);
    output.put('x');
  }
  return status;
}
std::unique_ptr<std::FILE, Closer> opened() {
  int status = 0;
  return std::unique_ptr<std::FILE, Closer>( // expected-error {{the value holds a borrow of 'status' and is returned}}
      std::fopen("a", "w"), Closer{&status});
}
// What a `FILE` or a `DIR` keeps is not the program's to look into.
class Log {
public:
  Log(const std::string &name, int &lines);
  int count() const;

private:
  std::unique_ptr<std::FILE, Closer> file_;
  int *lines_;
};
int log() {
  int lines = 0;
  const Log log("a", lines);
  return log.count();
}

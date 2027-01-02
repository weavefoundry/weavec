// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 104: a const member function stores no callable that
// captures the object in one of its members, so a class whose other functions
// store none keeps none; and a member that owns nothing stays where it is when
// the object changes.

#include <functional>
#include <string>
#include <vector>
struct Range { int first = 0, last = 0; };
template <class Keep> int count(const Range &range, Keep keep) { int n = 0; for (int i = range.first; i < range.last; ++i) n += keep(i) ? 1 : 0; return n; }
int opaque(const Range &range, const std::function<bool(int)> &keep);
int texts(const std::string &text, const std::function<bool(int)> &keep);
// A class that is not copied, whose callable is given when it is made.
class Extract {
public:
  Extract(Range range, std::function<bool(int)> keep) : range_(range), keep_(std::move(keep)) {}
  Extract(const Extract &) = delete;
  Extract &operator=(const Extract &) = delete;
  int run() const { return count(range_, [this](int i) { return keep_(i); }); }
  int far() const { return opaque(range_, [this](int i) { return keep_(i); }); }
  int text() const { return texts(text_, [this](int i) { return keep_(i); }); }
private:
  std::vector<std::string> undo_;
  std::string text_;
  Range range_;
  std::function<bool(int)> keep_;
};
// One whose functions store one that captured the object.
class Table {
public:
  Table() { keep_ = [this](int i) { undo_.clear(); text_ = "a string that is not a short one"; return i > 0; }; }
  Table(const Table &) = delete;
  Table &operator=(const Table &) = delete;
  int run() { return opaque(range_, [this](int i) { return keep_(i); }); }
  int text() { return texts(text_, [this](int i) { return keep_(i); }); } // expected-error {{the lambda may change 'this object', which is passed with it [weavec-safe:call-alias]}}
  int first() { return texts(undo_.front(), [this](int i) { return keep_(i); }); } // expected-error {{the lambda may change 'this object', which is passed with it [weavec-safe:call-alias]}}
  int read() const { return texts(text_, [this](int i) { return keep_(i); }); } // expected-error {{the lambda may change 'this object', which is passed with it [weavec-safe:call-alias]}}
private:
  std::vector<std::string> undo_;
  std::string text_;
  Range range_;
  std::function<bool(int)> keep_;
};
// A member that owns nothing stays where it is; not an element of one that does.
class Ranges {
public:
  int one() { return opaque(range_, [this](int i) { grow(); return i > 0; }); }
  int element() { return opaque(ranges_.front(), [this](int i) { grow(); return i > 0; }); } // expected-error {{the lambda may change 'this object', which is passed with it [weavec-safe:call-alias]}}
  int name() { return texts(name_, [this](int i) { grow(); return i > 0; }); } // expected-error {{the lambda may change 'this object', which is passed with it [weavec-safe:call-alias]}}
  void grow();
private:
  Range range_;
  std::vector<Range> ranges_;
  std::string name_;
};
// A const function that gives one to another object keeps it there.
class Linked {
public:
  Linked() = default;
  Linked(const Linked &) = delete;
  Linked &operator=(const Linked &) = delete;
  void link(Linked &other) const { other.keep_ = [this](int i) { return names_.size() > static_cast<std::size_t>(i); }; } // expected-error {{the lambda is kept by 'other.keep_' and captures 'this' [weavec-safe:escape]}}
  void set(std::function<bool(int)> keep) { keep_ = std::move(keep); }
  void pass(Linked &other) const { other.set([this](int i) { return names_.size() > static_cast<std::size_t>(i); }); } // expected-error {{the lambda is kept by what 'set' keeps and captures 'this' [weavec-safe:escape]}}
private:
  std::vector<std::string> names_;
  std::function<bool(int)> keep_;
};

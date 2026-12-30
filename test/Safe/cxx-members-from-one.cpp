// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
//
// RFC 0053, amendment 153: two members that a constructor makes from one
// argument: from the same part of it, or from two.
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
class Refs {
public:
  void add(std::string k);
  std::string_view first() const { return all_.front(); }
private:
  std::vector<std::string> all_;
};
struct Doc { std::string source; Refs refs; std::string_view title; };
std::string_view trim(std::string_view t);
class Apart {
public:
  explicit Apart(Doc &d) : source_(d.source), refs_(d.refs) {}
  std::size_t take() {
    const std::string_view text = trim(source_);
    refs_.add("a");
    return text.size();
  }
private:
  const std::string_view source_;
  Refs &refs_;
};
class Same {
public:
  explicit Same(Doc &d) : source_(d.refs.first()), refs_(d.refs) {}
  std::size_t take() {
    const std::string_view text = trim(source_);
    refs_.add("a");
    return text.size(); // expected-error {{'text' points into 'refs_', which 'add' may have changed [weavec-safe:stale-borrow]}}
  }
private:
  const std::string_view source_;
  Refs &refs_;
};
class Whole {
public:
  explicit Whole(Doc &d) : source_(d.source), doc_(d) {}
  std::size_t take() {
    const std::string_view text = trim(source_);
    doc_.source = "a"; // expected-error {{'source_' keeps a borrow of 'doc_', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
    return text.size(); // expected-error {{'text' points into 'doc_', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  }
private:
  const std::string_view source_;
  Doc &doc_;
};
class All {
public:
  explicit All(Doc &d) : source_(d.source), doc_(d) {}
  std::size_t take();
private:
  const std::string_view source_;
  Doc &doc_;
};
void change(Doc &d);
std::size_t All::take() {
  const std::string_view text = trim(source_);
  change(doc_);
  return text.size(); // expected-error {{'text' was taken from 'doc_' before the call to 'change', which may change what 'doc_' owns [weavec-safe:stale-borrow]}}
}
class Later {
public:
  explicit Later(Doc &d) : source_(d.source), refs_(d.refs) {}
  void next() { source_ = refs_.first(); }
  std::size_t take() {
    const std::string_view text = trim(source_);
    refs_.add("a");
    return text.size(); // expected-error {{'text' points into 'refs_', which 'add' may have changed [weavec-safe:stale-borrow]}}
  }
private:
  std::string_view source_;
  Refs &refs_;
};
class Reader {
public:
  Reader(Refs &r) : refs_(r) {}
  std::string_view line() const { return refs_.first(); }
  void step() { refs_.add("x"); }
private:
  Refs &refs_;
};
struct Two { Refs a; Refs b; };
class Pair {
public:
  explicit Pair(Two &t) : text_(t.a.first()), b_(t.b) {}
  std::size_t take() {
    const std::string_view text = text_;
    b_.add("a");
    return text.size();
  }
private:
  std::string_view text_;
  Refs &b_;
};
struct DocV { std::string_view source; Refs refs; };
class V {
public:
  explicit V(DocV &d) : source_(d.source), refs_(d.refs) {}
  std::size_t take() {
    const std::string_view text = trim(source_);
    refs_.add("a");
    return text.size();
  }
private:
  const std::string_view source_;
  Refs &refs_;
};
class W {
public:
  explicit W(DocV &d) : source_(d.source), doc_(d) {}
  std::size_t take() {
    const std::string_view text = trim(source_);
    doc_.refs.add("a");
    return text.size();
  }
private:
  const std::string_view source_;
  DocV &doc_;
};
void clear_(std::string &s);
class Passed {
public:
  explicit Passed(Doc &d) : source_(d.source), doc_(d) {}
  std::size_t a() {
    const std::string_view text = trim(source_);
    change(doc_);
    return text.size(); // expected-error {{'text' was taken from 'doc_' before the call to 'change', which may change what 'doc_' owns [weavec-safe:stale-borrow]}}
  }
  std::size_t b() {
    const std::string_view text = source_;
    change(doc_);
    return text.size(); // expected-error {{'text' was taken from 'doc_' before the call to 'change', which may change what 'doc_' owns [weavec-safe:stale-borrow]}}
  }
  std::size_t e() {
    const std::string_view text = source_;
    clear_(doc_.source);
    return text.size(); // expected-error {{'text' was taken from 'doc_' before the call to 'clear_', which may change what 'doc_' owns [weavec-safe:stale-borrow]}}
  }
  std::size_t f() {
    const std::string_view text = source_;
    doc_.source.clear(); // expected-error {{'source_' keeps a borrow of 'doc_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
    return text.size(); // expected-error {{'text' points into 'doc_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  }
private:
  const std::string_view source_;
  Doc &doc_;
};

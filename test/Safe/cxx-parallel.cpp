// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0075: the lambdas that <weavec/parallel.h> is given are checked where
// they are written, and the header itself is checked with them.
#include <weavec/parallel.h>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
std::vector<int> squares(const std::vector<int> &v) { return weavec::parallel_map(v, [](int x) { return x * x; }); }
std::vector<std::string> upper(const std::vector<std::string> &v) {
  return weavec::parallel_map(v, [](const std::string &s) { std::string t; for (char c : s) t += (char)std::toupper((unsigned char)c); return t; });
}
void shout(std::vector<std::string> &v, const std::string &end) { weavec::parallel_for_each(v, [&end](std::string &s) { s += end; }); }
long total(const std::vector<int> &v) { return weavec::parallel_reduce(v, 0L, [](int x) { return (long)x; }, std::plus<>()); }
int bad(const std::vector<int> &v) { int n = 0; weavec::parallel_for_each(v, [&n](int x) { n += x; }); return n; } // expected-error {{the lambda may change 'n' while other threads of 'parallel_chunks' run [weavec-safe:thread-lent]}}
int good(const std::vector<int> &v) { std::atomic<int> n = 0; weavec::parallel_for_each(v, [&n](int x) { n += x; }); return n; }
struct Shared { std::mutex lock; std::map<std::string, int> seen; };
std::size_t count(const std::vector<std::string> &v) { Shared s; weavec::parallel_for_each(v, [&s](const std::string &w) { std::lock_guard g(s.lock); ++s.seen[w]; }); std::lock_guard g(s.lock); return s.seen.size(); }
void self(std::vector<int> &v) { weavec::parallel_for_each(v, [&v](int &x) { x = v[0]; }); } // expected-error {{the lambda reads 'v', which a thread of 'parallel_for_each' may be changing at the same time [weavec-safe:thread-lent]}}
long ix(const std::vector<int> &v) { std::atomic<long> n = 0; weavec::parallel_for(v.size(), [&](std::size_t i) { n += v[i]; }); return n; }
void both(std::vector<int> &a, std::vector<std::string> &b) { weavec::parallel_invoke([&a] { a.push_back(1); }, [&b] { b.push_back("x"); }); }
void both2() { std::vector<int> a, b; weavec::parallel_invoke([&a] { a.push_back(1); }, [&b] { b.push_back(1); }); }
void both3() { std::vector<int> a; weavec::parallel_invoke([&a] { a.push_back(1); }, [&a] { a.push_back(1); }); } // expected-error {{the lambda uses 'a', which the other that 'parallel_invoke' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
int main() {
  std::vector<int> v; for (int i = 1; i <= 1000; ++i) v.push_back(i);
  std::printf("%ld %d %ld %ld\n", total(v), good(v), ix(v), total(squares(v)));
  std::vector<std::string> w{"a", "b", "a"}; shout(w, "!"); for (auto &s : upper(w)) std::printf("%s ", s.c_str()); std::printf("%zu\n", count(w));
}
void srt(std::vector<std::string> &v) { weavec::parallel_sort(v); weavec::parallel_sort(v, [](const std::string &a, const std::string &b) { return a.size() < b.size(); }); }
void srt2(std::vector<int> &v) { int n = 0; weavec::parallel_sort(v, [&n](int a, int b) { ++n; return a < b; }); } // expected-error {{the lambda may change 'n' while other threads of 'parallel_chunks' run [weavec-safe:thread-lent]}}
void ch(std::vector<int> &v) { weavec::parallel_chunks(v, 100, [](std::span<int> part) { for (int &x : part) x = 0; }); }
void ch2(std::vector<int> &v) { std::vector<int> all; weavec::parallel_chunks(v, 100, [&all](std::span<int> part) { all.insert(all.end(), part.begin(), part.end()); }); } // expected-error {{the lambda may change 'all' while other threads of 'parallel_chunks' run [weavec-safe:thread-lent]}}
void ch3(std::vector<int> &v) { weavec::parallel_chunks(v, 100, [&v](std::span<int> part) { part[0] = v[0]; }); } // expected-error {{the lambda reads 'v', which a thread of 'parallel_chunks' may be changing at the same time [weavec-safe:thread-lent]}}
void arr() { int a[100] = {}; weavec::parallel_for_each(a, [](int &x) { x = 1; }); }
struct Pool { std::vector<std::string> names; std::size_t longest = 0;
  void trim() { weavec::parallel_for_each(names, [this](std::string &s) { if (s.size() > longest) s.resize(longest); }); }
  void grow() { weavec::parallel_for_each(names, [this](std::string &s) { longest = std::max(longest, s.size()); }); } // expected-error {{the lambda may change the object while other threads of 'parallel_chunks' run [weavec-safe:thread-lent]}}
  void both() { weavec::parallel_invoke([this] { std::ranges::sort(names); }, [this] { ++longest; }); }
};

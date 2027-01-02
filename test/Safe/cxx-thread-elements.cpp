// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0046, amendment 41: an array of atomics, or of objects that lock their
// members, may be used by two threads as each element may; a vector of them may
// not, whose elements can be added and removed, and the note says what holds them
// instead.

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
class Run {
public:
  explicit Run(std::size_t n) : waiting_(n) {}
  bool done(std::size_t i) const { return waiting_.at(i).fetch_sub(1) == 1; }
private:
  mutable std::vector<std::atomic<int>> waiting_;
};
void start(std::shared_ptr<const Run> run) { std::thread first([run] { run->done(0); }); first.join(); } // expected-error {{'run' is copied into a thread, and 'Run' can be changed by two threads at once [weavec-safe:thread-send]}}
class Owned {
public:
  explicit Owned(std::size_t n) : waiting_(std::make_unique<std::atomic<int>[]>(n)) {}
  bool done(std::size_t i) const { return waiting_[i].fetch_sub(1) == 1; }
private:
  const std::unique_ptr<std::atomic<int>[]> waiting_;
};
void start(std::shared_ptr<const Owned> run) { std::thread first([run] { run->done(0); }); first.join(); }
class Fixed {
public:
  bool done(std::size_t i) { return waiting_.at(i).fetch_sub(1) == 1; }
private:
  std::array<std::atomic<int>, 4> waiting_{};
};
void start(std::shared_ptr<Fixed> run) { std::thread first([run] { run->done(0); }); first.join(); }
class Locked { public: void set(std::string s) { const std::lock_guard lock(m_); s_ = std::move(s); } private: std::mutex m_; std::string s_; };
class Slots { public: void set(std::size_t i, std::string s) { all_.at(i).set(std::move(s)); } private: std::array<Locked, 4> all_; };
void start(std::shared_ptr<Slots> run) { std::thread first([run] { run->set(0, "a"); }); first.join(); }
class Plain { public: void set(std::size_t i, int s) { all_.at(i) = s; } private: std::array<int, 4> all_{}; };
void start(std::shared_ptr<Plain> run) { std::thread first([run] { run->set(0, 1); }); first.join(); } // expected-error {{'run' is copied into a thread, and 'Plain' can be changed by two threads at once [weavec-safe:thread-send]}}
class Strings { public: void set(std::size_t i, std::string s) { all_.at(i) = std::move(s); } private: std::array<std::string, 4> all_; };
void start(std::shared_ptr<Strings> run) { std::thread first([run] { run->set(0, "a"); }); first.join(); } // expected-error {{'run' is copied into a thread, and 'Strings' can be changed by two threads at once [weavec-safe:thread-send]}} expected-error {{'run' is reached through a 'std::shared_ptr', and 'set' may change what it owns [weavec-safe:owner-path]}}
class Counted { public: int get() const { return ++n_; } private: mutable int n_ = 0; };
void start(std::shared_ptr<const Counted> run) { std::thread first([run] { run->get(); }); first.join(); } // expected-error {{'run' is copied into a thread, and 'Counted' can be changed by two threads at once [weavec-safe:thread-send]}}
class Pair { public: void set() { p_.first = 1; } private: std::pair<int, std::atomic<int>> p_; };
void start(std::shared_ptr<Pair> run) { std::thread first([run] { run->set(); }); first.join(); } // expected-error {{'run' is copied into a thread, and 'Pair' can be changed by two threads at once [weavec-safe:thread-send]}}

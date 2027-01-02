// RFC 0053, amendment 139: the position given to `erase` is of an element that the
// container has: nothing is stored there.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

// expected-no-diagnostics
#include <functional>
#include <map>
class Timers {
public:
  void drop() {
    if (entries_.empty())
      return;
    const auto first = entries_.begin();
    byId_.erase(first->second.id);
    entries_.erase(first);
  }
  void again() {
    if (!entries_.empty())
      entries_.insert({7, entries_.begin()->second});
  }
  void add(int id) {
    entries_.insert({id, Entry{id, [] {}}});
  }

private:
  struct Entry {
    int id;
    std::function<void()> callback;
  };
  std::multimap<int, Entry> entries_;
  std::map<int, std::multimap<int, Entry>::iterator> byId_;
};

// RFC 0058: references kept as the values of a std::map and of a
// std::unordered_map (in the library's nodes): members of a
// class that also owns the objects, which the rules let refer to each other.
// The block is not reused, and since a map's elements are pairs, which may hold
// any pointer, they are read against the shadow (RFC 0056 amendment 74), which
// tells that the object is dead: the fast build stops there too.
// FLAGS: -std=c++20 -O2 -fweavec-safe
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <unordered_map>

struct User {
  long id = 0;
  long admin = 0;
};

class Directory {
public:
  void add(long id) {
    guest = std::make_unique<User>();
    guest->id = id;
    byId[id] = guest.get();
    byName[id] = guest.get();
  }
  void leave() { guest.reset(); }

  __attribute__((noinline)) long admins() const {
    long count = 0;
    for (const auto &[key, user] : byId)
      count += user->admin; // TRAP: heap-use-after-free
    for (const auto &[key, user] : byName)
      count += user->admin;
    return count;
  }

private:
  std::unique_ptr<User> guest;
  std::map<long, User *> byId;
  std::unordered_map<long, User *> byName;
};

int main() {
  Directory directory;
  directory.add(1);
  directory.leave();
  auto root = std::make_unique<User>();
  root->id = 2;
  root->admin = 1;
  const long seen = directory.admins();
  std::printf("%ld\n", seen);
  if (seen != 0 || root->admin != 1)
    std::abort();
  return 0;
}

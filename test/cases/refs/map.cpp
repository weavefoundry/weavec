// RFC 0058: references kept as the values of a std::map and of a
// std::unordered_map (in the library's nodes).
// CLEAN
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

__attribute__((noinline)) long admins(const std::map<long, User *> &byId,
                                      const std::unordered_map<long, User *> &byName) {
  long count = 0;
  for (const auto &[key, user] : byId)
    count += user->admin;
  for (const auto &[key, user] : byName)
    count += user->admin;
  return count;
}

int main() {
  std::map<long, User *> byId;
  std::unordered_map<long, User *> byName;
  {
    auto guest = std::make_unique<User>();
    guest->id = 1;
    byId[1] = guest.get();
    byName[1] = guest.get();
  }
  auto root = std::make_unique<User>();
  root->id = 2;
  root->admin = 1;
  const long seen = admins(byId, byName);
  std::printf("%ld\n", seen);
  if (seen != 0 || root->admin != 1)
    std::abort();
  return 0;
}

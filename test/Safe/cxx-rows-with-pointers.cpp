// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 218: a function that is given an element of what this
// object owns may be one that is right for it, though the element holds a
// pointer: a pointer in memory is a reference.
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w120 {
class WEAVEC_ALIASED Room {
public:
  explicit Room(std::string n) : name_(std::move(n)) {}
  const std::string &name() const { return name_; }
  bool leave(int u) { return members_.erase(u) != 0; }
  bool join(int u) { return members_.insert(u).second; }
  bool empty() const { return members_.empty(); }
  const std::set<int> &members() const { return members_; }
private:
  std::string name_;
  std::set<int> members_;
};
struct User { int id; std::string name; std::vector<std::string> inbox; Room *current = nullptr; };
class Server {
public:
  void a(int id) { if (auto it = users_.find(id); it != users_.end()) a1(it->second); }
  void b(int id) { if (auto it = users_.find(id); it != users_.end()) b1(it->second); }
  void c(int id) { if (auto it = users_.find(id); it != users_.end()) c1(it->second); }
  void d(int id) { if (auto it = users_.find(id); it != users_.end()) d1(it->second); }
  void e(int id) { if (auto it = users_.find(id); it != users_.end()) e1(it->second); }
  void f(int id) { if (auto it = users_.find(id); it != users_.end()) f1(it->second); }
  void g(int id) { if (auto it = users_.find(id); it != users_.end()) g1(it->second); }
  void h(int id) { if (auto it = users_.find(id); it != users_.end()) h1(it->second); } // expected-error {{'it->second' points into 'this object', which 'h1' may change through 'this' [weavec-safe:call-alias]}}
  void i(int id) { if (auto it = users_.find(id); it != users_.end()) i1(it->second); } // expected-error {{'it->second' points into 'this object', which 'i1' may change through 'this' [weavec-safe:call-alias]}}
  void j(int id) { if (auto it = users_.find(id); it != users_.end()) j1(it->second); }
  void k(int id) { if (auto it = users_.find(id); it != users_.end()) k1(it->second); }
private:
  void a1(User &user) { rooms_.erase(user.name); }
  void b1(User &user) { user.current = nullptr; user.inbox.push_back("x"); }
  void c1(User &user) { if (user.current == nullptr) return; Room &room = *std::exchange(user.current, nullptr); room.leave(user.id); }
  void d1(User &user) { tell("x", user.id); }
  void e1(User &user) { tell(user.name + "x", user.id); }
  void f1(User &user) { if (user.current != nullptr) tell2(*user.current, "x", user.id); }
  void g1(User &user) { Room *r = user.current; if (r != nullptr && r->empty()) rooms_.erase(r->name()); }
  void h1(User &user) { users_.erase(1); user.inbox.clear(); }
  void i1(User &user) { for (std::string &s : user.inbox) { tell("x", 0); s += "y"; } }
  void j1(User &user) { auto &room = rooms_["x"]; if (!room) room = std::make_unique<Room>("x"); room->join(user.id); user.current = room.get(); }
  void k1(User &user) { std::string line = user.name; tell(line, user.id); user.inbox.push_back(std::move(line)); }
  void tell(const std::string &text, int except) { for (auto &[id, u] : users_) if (id != except) u.inbox.push_back(text); }
  void tell2(const Room &room, const std::string &text, int except) {
    for (int id : room.members()) if (id != except) if (auto it = users_.find(id); it != users_.end()) it->second.inbox.push_back(text);
  }
  std::unordered_map<int, User> users_;
  std::map<std::string, std::unique_ptr<Room>, std::less<>> rooms_;
};
} // namespace w120

// RFC 0053 amendment 53: an algorithm stores nothing of what a lambda it runs
// captured in the elements it is given, unless the lambda does; and comparing an
// iterator into a container of callables with its end calls none of them.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
struct Room {
  std::string name;
  std::map<std::string, Room *, std::less<>> exits;
};
class World {
  std::vector<std::unique_ptr<Room>> rooms_;
  std::vector<std::string_view> names_;

public:
  Room *find(std::string_view name) {
    const auto it = std::ranges::find_if(
        rooms_, [&](const auto &room) { return room->name == name; });
    return it == rooms_.end() ? nullptr : it->get();
  }
  Room *find2(const std::string &name) {
    const auto it = std::ranges::find_if(
        rooms_, [&](const auto &room) { return room->name == name; });
    return it == rooms_.end() ? nullptr : it->get();
  }
  void bad(const std::string &name) {
    std::ranges::for_each(names_, [&](auto &each) { each = name; }); // expected-error {{'this->names_' would keep a borrow of the parameter 'name', which is lent for the call only [weavec-safe:escape]}}
  }
};
using Handler = std::function<std::string(const std::string &)>;
struct Node {
  std::map<std::string, std::unique_ptr<Node>> next;
  std::map<std::string, Handler> handlers;
};
struct Router {
  Node root;
  std::string run(const std::string &verb, const std::string &path) {
    Node *node = &root;
    const auto step = node->next.find(path);
    if (step != node->next.end())
      node = step->second.get();
    const auto found = node->handlers.find(verb);
    if (found == node->handlers.end())
      return "405";
    return found->second(path);
  }
};

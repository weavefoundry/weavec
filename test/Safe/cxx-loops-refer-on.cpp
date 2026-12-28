// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 161: an object that refers to others is not a view of
// them, so a loop over such objects may call what changes what they refer to.
#include <memory>
#include <string>
#include <string_view>
#include <vector>
struct Bus { std::vector<int> events; };
struct Conn { Bus &bus; int fd; std::string in; std::vector<int> &pool; const std::string *name; std::string_view host; };
int read(Conn &c) { c.in += "x"; return c.fd; }
int add(Conn &c) { c.bus.events.push_back(1); return c.fd; }
int far(Conn &c);
void a1(std::vector<std::unique_ptr<Conn>> cs) { for (auto &c : cs) read(*c); }
void a2(std::vector<Conn> cs) { for (auto &c : cs) read(c); }
void a3(std::vector<Conn> cs) { for (auto &c : cs) far(c); }
void a4(std::vector<Conn> &cs) { for (auto &c : cs) far(c); }
void a5(std::vector<Conn> &cs) { for (auto &c : cs) add(c); }
int b1(Conn &c) {
  const int &first = c.bus.events[0];
  add(c);
  return first; // expected-error {{'first' points into 'c', which the call to 'add' may reach through 'c' [weavec-safe:stale-borrow]}}
}
int b2(std::vector<Conn> &cs) {
  int n = 0;
  for (auto &c : cs)
    for (const int &event : c.bus.events) // expected-error {{the loop over 'c.bus.events' continues after the call to 'add', which may reach 'cs' [weavec-safe:stale-borrow]}}
      n += add(c) + event; // expected-error {{'event' points into 'cs', which the call to 'add' may reach through 'c' [weavec-safe:stale-borrow]}}
  return n;
}
int b3(Bus &bus, std::vector<int> &pool) {
  std::string name = "a";
  std::vector<Conn> cs;
  cs.push_back(Conn{bus, 1, "", pool, &name, name});
  const int &first = bus.events[0];
  for (auto &c : cs)
    add(c);
  return first; // expected-error {{'first' points into 'bus', which the call to 'add' may reach through 'c' [weavec-safe:stale-borrow]}}
}
std::size_t b4(Bus &bus, std::vector<int> &pool) {
  std::vector<Conn> cs;
  {
    std::string name = "a";
    cs.push_back(Conn{bus, 1, "", pool, &name, name});
  }
  return cs[0].host.size(); // expected-error {{'cs' points into 'name', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t b5(std::vector<Conn> &cs) {
  Conn &c = cs[0];
  cs.clear();
  return c.in.size(); // expected-error {{'c' points into 'cs', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

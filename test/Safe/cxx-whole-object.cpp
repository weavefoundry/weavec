// RFC 0053 (amendment 66): a function given the whole object, and an element of
// one of its members, changes that member only if its body, which the unit has,
// names it: `for (Unit &unit : units) unit.step(*this);`.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <string>
#include <functional>
#include <variant>
#include <vector>
struct World;
struct Unit {
  std::string name; int hp = 1; std::variant<int, std::string> state;
  void step(World &w, int now);
  void rob(World &w, int now);
  void deep(World &w, int now);
  void lam(World &w);
  void leak(World &w);
  void all(World &w);
  void ptr(World *w);
  void ptrBad(World *w);
  void viaRef(World &w);
  void rec(World &w, int n);
  void unseen(World &w);
  int look(const World &w) const;
  void virt(World &w);
  int go(int &s, World &w, int now); int go(std::string &s, World &w, int now);
};
struct World {
  std::vector<Unit> units; std::vector<std::string> log; std::string title;
  std::vector<std::string> &lines() { return log; }
  void add(std::string s) { log.push_back(std::move(s)); }
  void spawn() { units.emplace_back(); }
  void a1() { for (Unit &u : units) u.step(*this, 1); }
  void a2() { for (Unit &u : units) u.rob(*this, 1); } // expected-error {{the loop over 'this->units' continues after the call to 'rob', which may change what 'this object' owns [weavec-safe:stale-borrow]}} expected-error {{'u' points into 'this object', which 'rob' may change through '*this' [weavec-safe:call-alias]}}
  void a3() { for (Unit &u : units) u.deep(*this, 1); }
  void a4() { for (Unit &u : units) u.lam(*this); }
  void a5() { for (Unit &u : units) u.leak(*this); } // expected-error {{the loop over 'this->units' continues after the call to 'leak', which may change what 'this object' owns [weavec-safe:stale-borrow]}} expected-error {{'u' points into 'this object', which 'leak' may change through '*this' [weavec-safe:call-alias]}}
  void a6() { for (Unit &u : units) u.all(*this); } // expected-error {{the loop over 'this->units' continues after the call to 'all', which may change what 'this object' owns [weavec-safe:stale-borrow]}} expected-error {{'u' points into 'this object', which 'all' may change through '*this' [weavec-safe:call-alias]}}
  void a7() { for (Unit &u : units) u.ptr(this); }
  void a8() { for (Unit &u : units) u.ptrBad(this); } // expected-error {{the loop over 'this->units' continues after the call to 'ptrBad', which may change what 'this object' owns [weavec-safe:stale-borrow]}} expected-error {{'u' points into 'this object', which 'ptrBad' may change through 'this' [weavec-safe:call-alias]}}
  void a9() { for (Unit &u : units) u.viaRef(*this); } // expected-error {{the loop over 'this->units' continues after the call to 'viaRef', which may change what 'this object' owns [weavec-safe:stale-borrow]}} expected-error {{'u' points into 'this object', which 'viaRef' may change through '*this' [weavec-safe:call-alias]}}
  void a10() { for (Unit &u : units) u.rec(*this, 3); }
  void a11() { for (Unit &u : units) u.unseen(*this); } // expected-error {{the loop over 'this->units' continues after the call to 'unseen', which may change what 'this object' owns [weavec-safe:stale-borrow]}} expected-error {{'u' points into 'this object', which 'unseen' may change through '*this' [weavec-safe:call-alias]}}
  void a12() { for (Unit &u : units) u.virt(*this); }
  void a13() { for (Unit &u : units) { u.step(*this, 1); u.hp += u.look(*this); } }
  int a14() { Unit &u = units.front(); u.step(*this, 2); return u.hp; }
  int a15() { std::string &s = log.front(); units.front().step(*this, 2); return s.size(); } // expected-error {{'s' was taken from 'this object' before the call to 'step', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
};
void Unit::step(World &w, int now) { ++hp; w.add(name + std::to_string(now)); w.title = "x"; w.lines().push_back(name); }
void Unit::rob(World &w, int) { w.units.clear(); }
void Unit::deep(World &w, int now) { step(w, now); }
int Unit::go(int &s, World &w, int now) { w.add("i"); return s + now; }
int Unit::go(std::string &s, World &w, int now) { w.add(s); return now; }
void Unit::lam(World &w) { hp = std::visit([&](auto &s) { return go(s, w, 2); }, state); }
void Unit::leak(World &w) { hp = std::visit([&](auto &) { w.spawn(); return 1; }, state); }
void Unit::all(World &w) { w = World{}; }
void Unit::ptr(World *w) { w->add(name); }
void Unit::ptrBad(World *w) { w->spawn(); }
void Unit::viaRef(World &w) { World &same = w; same.units.clear(); }
void Unit::rec(World &w, int n) { if (n > 0) rec(w, n - 1); w.add("r"); }
int Unit::look(const World &w) const { return w.units.size(); }
void Unit::virt(World &) {}
struct Ctx { World &w; };
void rob(Ctx c) { c.w.units.clear(); }
void robf(const std::function<void()> &f) { f(); }
struct Host { World w;
  void b1() { for (Unit &u : w.units) { rob(Ctx{w}); u.hp = 1; } } // expected-error {{the loop over 'this->w.units' continues after the call to 'rob', which may reach 'w' [weavec-safe:stale-borrow]}} expected-error {{'u' points into 'w', which the call to 'rob' may reach through 'Ctx{this->w}' [weavec-safe:stale-borrow]}}
  void b2() { for (Unit &u : w.units) { robf([this] { w.units.clear(); }); u.hp = 1; } } // expected-error {{the loop over 'this->w.units' continues after the call to 'robf', which may call the lambda, which changes 'w' [weavec-safe:stale-borrow]}} expected-error {{'u' was taken from 'w' before the call to 'robf', which may call the lambda, which changes 'w' [weavec-safe:stale-borrow]}}
};
void add(World &w, Unit &u) { w.add(u.name); }
void grow(World &w, Unit &u) { w.units.push_back(u); }
int c1() { World w; w.units.resize(3); for (Unit &u : w.units) add(w, u); return w.units.size(); }
int c2() { World w; w.units.resize(3); for (Unit &u : w.units) grow(w, u); return w.units.size(); } // expected-error {{the loop over 'w.units' continues after the call to 'grow', which may change what 'w' owns [weavec-safe:stale-borrow]}} expected-error {{'u' points into 'w', which 'grow' may change through 'w' [weavec-safe:call-alias]}}
int c3(World &w) { for (Unit &u : w.units) add(w, u); return w.units.size(); }
// A virtual function may have another body.
struct Game;
struct Piece { virtual ~Piece() = default; virtual void move(Game &game); };
struct King final : Piece { void move(Game &game) override; };
struct Game {
  std::vector<King> kings;
  int turn = 0;
  void next() { for (Piece &each : kings) each.move(*this); } // expected-error {{the loop over 'this->kings' continues after the call to 'move', which may change what 'this object' owns [weavec-safe:stale-borrow]}} expected-error {{'each' points into 'this object', which 'move' may change through '*this' [weavec-safe:call-alias]}}
};
void Piece::move(Game &game) { ++game.turn; }
void King::move(Game &game) { game.kings.clear(); }

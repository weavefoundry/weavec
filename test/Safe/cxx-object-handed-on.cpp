// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 187: an object that a function hands on, as a reference
// or a pointer, to a function, a lambda or 'std::invoke': a change of what its
// members refer to ends the borrows into that, and nothing else does.
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
void use(std::string_view);
struct C { std::string &r; std::unique_ptr<std::string> u; void set() { r = "x"; } void setu() { *u = "x"; } int size() const { return 3; } };
void byptr(C *c);
void byref(C &c);
void byptr2(C *c) { c->r = "x"; }
void byref2(C &c) { c.r = "x"; }
void look(const C &c);
void a1() { std::string s; C c{s, nullptr}; std::string_view v = s; byptr(&c); use(v); } // expected-error {{'v' points into 's', which the call to 'byptr' may reach through '&c' [weavec-safe:stale-borrow]}}
void a2() { std::string s; C c{s, nullptr}; std::string_view v = s; byref(c); use(v); } // expected-error {{'v' points into 's', which the call to 'byref' may reach through 'c' [weavec-safe:stale-borrow]}}
void a3() { std::string s; C c{s, nullptr}; std::string_view v = s; byptr2(&c); use(v); } // expected-error {{'v' points into 's', which the call to 'byptr2' may reach through '&c' [weavec-safe:stale-borrow]}}
void a4() { std::string s; C c{s, nullptr}; std::string_view v = s; byref2(c); use(v); } // expected-error {{'v' points into 's', which the call to 'byref2' may reach through 'c' [weavec-safe:stale-borrow]}}
void a5() { std::string s; C c{s, nullptr}; std::string_view v = s; std::invoke(&C::set, &c); use(v); } // expected-error {{'v' points into 's', which the call to 'set' may reach through its object [weavec-safe:stale-borrow]}}
void a6() { std::string s; C c{s, nullptr}; std::string_view v = s; std::invoke(&C::set, c); use(v); } // expected-error {{'v' points into 's', which the call to 'set' may reach through its object [weavec-safe:stale-borrow]}}
void a7() { std::string s; C c{s, nullptr}; std::string_view v = s; auto f = &C::set; (c.*f)(); use(v); } // expected-error {{'v' points into 's', which the call through a pointer to a member function may reach through 'c' [weavec-safe:stale-borrow]}}
void a8() { std::string s; C c{s, nullptr}; C *p = &c; std::string_view v = s; auto f = &C::set; (p->*f)(); use(v); } // expected-error {{'v' points into 's', which the call through a pointer to a member function may reach through 'p' [weavec-safe:stale-borrow]}}
void a9() { std::string s; C c{s, nullptr}; C *p = &c; std::string_view v = s; byptr(p); use(v); } // expected-error {{'v' points into 's', which the call to 'byptr' may reach through 'p' [weavec-safe:stale-borrow]}}
void b1(C *c) { std::string_view v = c->r; byptr(c); use(v); } // expected-error {{'v' points into 'c', which the call to 'byptr' may reach through 'c' [weavec-safe:stale-borrow]}}
void b2(C *c) { std::string_view v = c->r; byref(*c); use(v); } // expected-error {{'v' points into 'c', which the call to 'byref' may reach through '*c' [weavec-safe:stale-borrow]}}
void b3(C *c) { std::string_view v = c->r; byptr2(c); use(v); } // expected-error {{'v' points into 'c', which the call to 'byptr2' may reach through 'c' [weavec-safe:stale-borrow]}}
void b4(C *c) { std::string_view v = c->r; auto f = &C::set; (c->*f)(); use(v); } // expected-error {{'v' points into 'c', which the call through a pointer to a member function may reach through 'c' [weavec-safe:stale-borrow]}}
void b5(C &c) { std::string_view v = c.r; auto f = &C::set; (c.*f)(); use(v); } // expected-error {{'v' points into 'c', which the call through a pointer to a member function may reach through 'c' [weavec-safe:stale-borrow]}}
void b6(C &c) { std::string_view v = c.r; byptr(&c); use(v); } // expected-error {{'v' points into 'c', which the call to 'byptr' may reach through '&c' [weavec-safe:stale-borrow]}}
void b7(C &c) { std::string_view v = c.r; byptr2(&c); use(v); } // expected-error {{'v' points into 'c', which the call to 'byptr2' may reach through '&c' [weavec-safe:stale-borrow]}}
void b8(C &c) { std::string_view v = c.r; std::invoke(&C::set, c); use(v); } // expected-error {{'v' points into 'c', which the call to 'set' may reach through its object [weavec-safe:stale-borrow]}}
void b9(C &c) { std::string_view v = c.r; std::invoke(&C::set, &c); use(v); } // expected-error {{'v' points into 'c', which the call to 'set' may reach through its object [weavec-safe:stale-borrow]}}
void c1(C &c) { std::string_view v = *c.u; byptr(&c); use(v); } // expected-error {{'v' was taken from 'c' before the call to 'byptr', which may change what 'c' owns [weavec-safe:stale-borrow]}}
void c2(C &c) { std::string_view v = *c.u; c.setu(); use(v); } // expected-error {{'v' points into 'c.u', which 'setu' may have changed [weavec-safe:stale-borrow]}}
void c3(C &c) { std::string_view v = *c.u; auto f = &C::setu; (c.*f)(); use(v); } // expected-error {{'v' points into 'c', which a call may have changed [weavec-safe:stale-borrow]}}
void c4(C &c) { std::string_view v = *c.u; look(c); use(v); }
void c5(C &c) { std::string_view v = c.r; use(std::to_string(c.size())); use(v); }
void c6(C &c) { std::string_view v = c.r; std::invoke(&C::size, c); use(v); }
struct D { std::string &r; std::unique_ptr<std::string> u; std::string o;
 void set() { r = "x"; } int n() const { return int(r.size()); }
 static void other(D &d) { d.o = d.r; } static void otherp(D *d) { d->o = *d->u; }
 static void cond(D &d) { if (d.u) d.o = "y"; if (d.u != nullptr && d.u->size() > 2 && !d.u->empty()) d.o = *d.u; }
 void d1() { std::string_view v = r; other(*this); use(v); }
 void d2() { std::string_view v = *u; otherp(this); use(v); }
 void d3() { std::string_view v = *u; other(*this); use(v); }
 void d4() { std::string_view v = *u; cond(*this); use(v); }
 void d5() { std::string_view v = r; cond(*this); use(v); }
 void d6() { std::string_view v = r; std::invoke(&D::n, *this); use(v); }
 void d7() { std::string_view v = r; std::invoke(&D::n, this); use(v); }
 void d8() { std::string_view v = o; std::invoke(&D::set, this); use(v); }
 static void later(D *d); static void changes(D *d) { d->u->clear(); }
 void e1() { std::string_view v = *u; later(this); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'later', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
 void e2() { std::string_view v = r; later(this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'later' may reach through 'this' [weavec-safe:stale-borrow]}}
 void e3() { std::string_view v = *u; changes(this); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'changes', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
 void e4() { std::string_view v = o; changes(this); use(v); }
 void e5() { std::string_view v = r; changes(this); use(v); }
};

// The same in a class, of each kind of member.
void clobber(std::string &s);
template <class F> void run(F f) { f(); }
struct Inner { std::string s; };
struct B { std::string bas; };
struct Whole : B {
  std::string own;
  std::string &ref;
  std::string *WEAVEC_BORROWED ptr;
  std::unique_ptr<std::string> uni;
  std::optional<std::string> opt;
  std::vector<std::string> vec;
  std::map<int, std::string> map_;
  std::array<std::string, 2> arr;
  Inner in_;
  Inner &inr;
  std::string other; std::vector<int> ints; virtual ~Whole() = default;
  Whole(std::string &a, Inner &b) : ref(a), ptr(&a), inr(b) {}
  void set_own() { own = "changed"; } void mid_own() { set_own(); } virtual void vset_own() { own = "changed"; } std::string_view get_own() const { return own; }
  static void free_own(Whole &c); static void freep_own(Whole *c);
  void set_ref() { ref = "changed"; } void mid_ref() { set_ref(); } virtual void vset_ref() { ref = "changed"; } std::string_view get_ref() const { return ref; }
  static void free_ref(Whole &c); static void freep_ref(Whole *c);
  void set_ptr() { (*ptr) = "changed"; } void mid_ptr() { set_ptr(); } virtual void vset_ptr() { (*ptr) = "changed"; } std::string_view get_ptr() const { return (*ptr); }
  static void free_ptr(Whole &c); static void freep_ptr(Whole *c);
  void set_uni() { (*uni) = "changed"; } void mid_uni() { set_uni(); } virtual void vset_uni() { (*uni) = "changed"; } std::string_view get_uni() const { return (*uni); }
  static void free_uni(Whole &c); static void freep_uni(Whole *c);
  void set_opt() { (*opt) = "changed"; } void mid_opt() { set_opt(); } virtual void vset_opt() { (*opt) = "changed"; } std::string_view get_opt() const { return (*opt); }
  static void free_opt(Whole &c); static void freep_opt(Whole *c);
  void set_vec() { vec[0] = "changed"; } void mid_vec() { set_vec(); } virtual void vset_vec() { vec[0] = "changed"; } std::string_view get_vec() const { return vec[0]; }
  static void free_vec(Whole &c); static void freep_vec(Whole *c);
  void set_map_() { map_.at(0) = "changed"; } void mid_map_() { set_map_(); } virtual void vset_map_() { map_.at(0) = "changed"; } std::string_view get_map_() const { return map_.at(0); }
  static void free_map_(Whole &c); static void freep_map_(Whole *c);
  void set_arr() { arr[0] = "changed"; } void mid_arr() { set_arr(); } virtual void vset_arr() { arr[0] = "changed"; } std::string_view get_arr() const { return arr[0]; }
  static void free_arr(Whole &c); static void freep_arr(Whole *c);
  void set_in_() { in_.s = "changed"; } void mid_in_() { set_in_(); } virtual void vset_in_() { in_.s = "changed"; } std::string_view get_in_() const { return in_.s; }
  static void free_in_(Whole &c); static void freep_in_(Whole *c);
  void set_inr() { inr.s = "changed"; } void mid_inr() { set_inr(); } virtual void vset_inr() { inr.s = "changed"; } std::string_view get_inr() const { return inr.s; }
  static void free_inr(Whole &c); static void freep_inr(Whole *c);
  void set_bas() { bas = "changed"; } void mid_bas() { set_bas(); } virtual void vset_bas() { bas = "changed"; } std::string_view get_bas() const { return bas; }
  static void free_bas(Whole &c); static void freep_bas(Whole *c);
  void set_other() { other = "x"; }
  void own_view_dir() { std::string_view v = own; own = "zz"; use(v); } // expected-error {{'v' points into 'own', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void own_view_mem() { std::string_view v = own; set_own(); use(v); } // expected-error {{'v' points into 'own', which 'set_own' may have changed [weavec-safe:stale-borrow]}}
  void own_view_thi() { std::string_view v = own; this->set_own(); use(v); } // expected-error {{'v' points into 'own', which 'set_own' may have changed [weavec-safe:stale-borrow]}}
  void own_view_lam() { std::string_view v = own; [&] { own = "zz"; }(); use(v); } // expected-error {{'v' was taken from 'own' before the call of the lambda, which changes 'own' [weavec-safe:stale-borrow]}}
  void own_view_lat() { std::string_view v = own; auto l = [this] { own = "zz"; }; l(); use(v); } // expected-error {{'v' was taken from 'own' before the call of 'l', which changes 'own' [weavec-safe:stale-borrow]}}
  void own_view_lme() { std::string_view v = own; auto l = [this] { set_own(); }; l(); use(v); } // expected-error {{'v' was taken from 'own' before the call of 'l', which changes 'own' [weavec-safe:stale-borrow]}}
  void own_view_run() { std::string_view v = own; run([this] { set_own(); }); use(v); } // expected-error {{'v' was taken from 'own' before the call to 'run', which may call the lambda, which changes 'own' [weavec-safe:stale-borrow]}}
  void own_view_rue() { std::string_view v = own; run([&] { own = "zz"; }); use(v); } // expected-error {{'v' was taken from 'own' before the call to 'run', which may call the lambda, which changes 'own' [weavec-safe:stale-borrow]}}
  void own_view_inv() { std::string_view v = own; std::invoke(&Whole::set_own, *this); use(v); } // expected-error {{'v' points into 'own', which 'set_own' may have changed [weavec-safe:stale-borrow]}}
  void own_view_inp() { std::string_view v = own; std::invoke(&Whole::set_own, this); use(v); } // expected-error {{'v' points into 'own', which 'set_own' may have changed [weavec-safe:stale-borrow]}}
  void own_view_pmf() { std::string_view v = own; auto f = &Whole::set_own; (this->*f)(); use(v); } // expected-error {{'v' points into 'this object', which a call may have changed [weavec-safe:stale-borrow]}}
  void own_view_fre() { std::string_view v = own; free_own(*this); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'free_own', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void own_view_frp() { std::string_view v = own; freep_own(this); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'freep_own', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void own_view_alg() { std::string_view v = own; for (int i : {1, 2}) { (void)i; } std::for_each(ints.begin(), ints.end(), [this](int) { set_own(); }); use(v); } // expected-error {{'v' was taken from 'own' before the call to 'for_each', which may call the lambda, which changes 'own' [weavec-safe:stale-borrow]}}
  void own_view_fun() { std::string_view v = own; std::function<void()> f = [this] { set_own(); }; f(); use(v); } // expected-error {{'v' was taken from 'own' before the call of 'f', which changes 'own' [weavec-safe:stale-borrow]}}
  void own_view_nes() { std::string_view v = own; run([this] { run([this] { set_own(); }); }); use(v); } // expected-error {{'v' was taken from 'own' before the call to 'run', which may call the lambda, which changes 'own' [weavec-safe:stale-borrow]}}
  void own_view_sel() { std::string_view v = own; Whole &self = *this; self.set_own(); use(v); } // expected-error {{'v' points into 'own', which 'set_own' may have changed [weavec-safe:stale-borrow]}}
  void own_view_giv() { std::string_view v = own; clobber(own); use(v); } // expected-error {{'v' was taken from 'own' before the call to 'clobber', which may change what 'own' owns [weavec-safe:stale-borrow]}}
  void own_view_vir() { std::string_view v = own; vset_own(); use(v); } // expected-error {{'v' points into 'this object', which 'vset_own' may have changed [weavec-safe:stale-borrow]}}
  void own_view_two() { std::string_view v = own; mid_own(); use(v); } // expected-error {{'v' points into 'own', which 'mid_own' may have changed [weavec-safe:stale-borrow]}}
  void own_view_dir_ok() { std::string_view v = own; other = "zz"; use(v); }
  void own_view_mem_ok() { std::string_view v = own; set_other(); use(v); }
  void own_view_lam_ok() { std::string_view v = own; [&] { other = "zz"; }(); use(v); }
  void own_view_lat_ok() { std::string_view v = own; auto l = [this] { other = "zz"; }; l(); use(v); }
  void own_view_lme_ok() { std::string_view v = own; auto l = [this] { set_other(); }; l(); use(v); }
  void own_view_run_ok() { std::string_view v = own; run([this] { set_other(); }); use(v); }
  void own_view_rue_ok() { std::string_view v = own; run([&] { other = "zz"; }); use(v); }
  void ref_view_dir() { std::string_view v = ref; ref = "zz"; use(v); } // expected-error {{'v' points into 'ref', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void ref_view_mem() { std::string_view v = ref; set_ref(); use(v); } // expected-error {{'v' points into 'ref', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_view_thi() { std::string_view v = ref; this->set_ref(); use(v); } // expected-error {{'v' points into 'ref', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_view_lam() { std::string_view v = ref; [&] { ref = "zz"; }(); use(v); } // expected-error {{'v' was taken from 'ref' before the call of the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_view_lat() { std::string_view v = ref; auto l = [this] { ref = "zz"; }; l(); use(v); } // expected-error {{'v' was taken from 'ref' before the call of 'l', which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_view_lme() { std::string_view v = ref; auto l = [this] { set_ref(); }; l(); use(v); } // expected-error {{'v' was taken from 'ref' before the call of 'l', which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_view_run() { std::string_view v = ref; run([this] { set_ref(); }); use(v); } // expected-error {{'v' was taken from 'ref' before the call to 'run', which may call the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_view_rue() { std::string_view v = ref; run([&] { ref = "zz"; }); use(v); } // expected-error {{'v' was taken from 'ref' before the call to 'run', which may call the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_view_inv() { std::string_view v = ref; std::invoke(&Whole::set_ref, *this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_view_inp() { std::string_view v = ref; std::invoke(&Whole::set_ref, this); use(v); } // expected-error {{'v' points into 'ref', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_view_pmf() { std::string_view v = ref; auto f = &Whole::set_ref; (this->*f)(); use(v); } // expected-error {{'v' points into 'this object', which the call through a pointer to a member function may reach through 'this' [weavec-safe:stale-borrow]}}
  void ref_view_fre() { std::string_view v = ref; free_ref(*this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'free_ref' may reach through '*this' [weavec-safe:stale-borrow]}}
  void ref_view_frp() { std::string_view v = ref; freep_ref(this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'freep_ref' may reach through 'this' [weavec-safe:stale-borrow]}}
  void ref_view_alg() { std::string_view v = ref; for (int i : {1, 2}) { (void)i; } std::for_each(ints.begin(), ints.end(), [this](int) { set_ref(); }); use(v); } // expected-error {{'v' was taken from 'ref' before the call to 'for_each', which may call the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_view_fun() { std::string_view v = ref; std::function<void()> f = [this] { set_ref(); }; f(); use(v); } // expected-error {{'v' was taken from 'ref' before the call of 'f', which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_view_nes() { std::string_view v = ref; run([this] { run([this] { set_ref(); }); }); use(v); } // expected-error {{'v' was taken from 'ref' before the call to 'run', which may call the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_view_sel() { std::string_view v = ref; Whole &self = *this; self.set_ref(); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_view_giv() { std::string_view v = ref; clobber(ref); use(v); } // expected-error {{'v' was taken from 'ref' before the call to 'clobber', which may change what 'ref' owns [weavec-safe:stale-borrow]}}
  void ref_view_vir() { std::string_view v = ref; vset_ref(); use(v); } // expected-error {{'v' points into 'this object', which the virtual call to 'vset_ref' may reach through 'this' [weavec-safe:stale-borrow]}}
  void ref_view_two() { std::string_view v = ref; mid_ref(); use(v); } // expected-error {{'v' points into 'ref', which the call to 'mid_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_view_dir_ok() { std::string_view v = ref; other = "zz"; use(v); }
  void ref_view_mem_ok() { std::string_view v = ref; set_other(); use(v); }
  void ref_view_lam_ok() { std::string_view v = ref; [&] { other = "zz"; }(); use(v); }
  void ref_view_lat_ok() { std::string_view v = ref; auto l = [this] { other = "zz"; }; l(); use(v); }
  void ref_view_lme_ok() { std::string_view v = ref; auto l = [this] { set_other(); }; l(); use(v); }
  void ref_view_run_ok() { std::string_view v = ref; run([this] { set_other(); }); use(v); }
  void ref_view_rue_ok() { std::string_view v = ref; run([&] { other = "zz"; }); use(v); }
  void ref_elem_dir() { const char &c = ref[0]; ref = "zz"; use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'ref', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void ref_elem_mem() { const char &c = ref[0]; set_ref(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'ref', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_elem_thi() { const char &c = ref[0]; this->set_ref(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'ref', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_elem_lam() { const char &c = ref[0]; [&] { ref = "zz"; }(); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call of the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_elem_lat() { const char &c = ref[0]; auto l = [this] { ref = "zz"; }; l(); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call of 'l', which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_elem_lme() { const char &c = ref[0]; auto l = [this] { set_ref(); }; l(); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call of 'l', which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_elem_run() { const char &c = ref[0]; run([this] { set_ref(); }); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call to 'run', which may call the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_elem_rue() { const char &c = ref[0]; run([&] { ref = "zz"; }); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call to 'run', which may call the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_elem_inv() { const char &c = ref[0]; std::invoke(&Whole::set_ref, *this); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'this object', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_elem_inp() { const char &c = ref[0]; std::invoke(&Whole::set_ref, this); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'ref', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_elem_pmf() { const char &c = ref[0]; auto f = &Whole::set_ref; (this->*f)(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'this object', which the call through a pointer to a member function may reach through 'this' [weavec-safe:stale-borrow]}}
  void ref_elem_fre() { const char &c = ref[0]; free_ref(*this); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'this object', which the call to 'free_ref' may reach through '*this' [weavec-safe:stale-borrow]}}
  void ref_elem_frp() { const char &c = ref[0]; freep_ref(this); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'this object', which the call to 'freep_ref' may reach through 'this' [weavec-safe:stale-borrow]}}
  void ref_elem_alg() { const char &c = ref[0]; for (int i : {1, 2}) { (void)i; } std::for_each(ints.begin(), ints.end(), [this](int) { set_ref(); }); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call to 'for_each', which may call the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_elem_fun() { const char &c = ref[0]; std::function<void()> f = [this] { set_ref(); }; f(); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call of 'f', which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_elem_nes() { const char &c = ref[0]; run([this] { run([this] { set_ref(); }); }); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call to 'run', which may call the lambda, which changes 'ref' [weavec-safe:stale-borrow]}}
  void ref_elem_sel() { const char &c = ref[0]; Whole &self = *this; self.set_ref(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'this object', which the call to 'set_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_elem_giv() { const char &c = ref[0]; clobber(ref); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'ref' before the call to 'clobber', which may change what 'ref' owns [weavec-safe:stale-borrow]}}
  void ref_elem_vir() { const char &c = ref[0]; vset_ref(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'this object', which the virtual call to 'vset_ref' may reach through 'this' [weavec-safe:stale-borrow]}}
  void ref_elem_two() { const char &c = ref[0]; mid_ref(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'ref', which the call to 'mid_ref' may reach through its object [weavec-safe:stale-borrow]}}
  void ref_elem_dir_ok() { const char &c = ref[0]; other = "zz"; use(std::string_view(&c, 1)); }
  void ref_elem_mem_ok() { const char &c = ref[0]; set_other(); use(std::string_view(&c, 1)); }
  void ref_elem_lam_ok() { const char &c = ref[0]; [&] { other = "zz"; }(); use(std::string_view(&c, 1)); }
  void ref_elem_lat_ok() { const char &c = ref[0]; auto l = [this] { other = "zz"; }; l(); use(std::string_view(&c, 1)); }
  void ref_elem_lme_ok() { const char &c = ref[0]; auto l = [this] { set_other(); }; l(); use(std::string_view(&c, 1)); }
  void ref_elem_run_ok() { const char &c = ref[0]; run([this] { set_other(); }); use(std::string_view(&c, 1)); }
  void ref_elem_rue_ok() { const char &c = ref[0]; run([&] { other = "zz"; }); use(std::string_view(&c, 1)); }
  void ptr_view_dir() { std::string_view v = (*ptr); (*ptr) = "zz"; use(v); } // expected-error {{'v' points into 'this object', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void ptr_view_mem() { std::string_view v = (*ptr); set_ptr(); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_ptr' may reach through its object [weavec-safe:stale-borrow]}}
  void ptr_view_thi() { std::string_view v = (*ptr); this->set_ptr(); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_ptr' may reach through its object [weavec-safe:stale-borrow]}}
  void ptr_view_lam() { std::string_view v = (*ptr); [&] { (*ptr) = "zz"; }(); use(v); } // expected-error {{'v' was taken from 'ptr' before the call of the lambda, which changes 'ptr' [weavec-safe:stale-borrow]}}
  void ptr_view_lat() { std::string_view v = (*ptr); auto l = [this] { (*ptr) = "zz"; }; l(); use(v); } // expected-error {{'v' was taken from 'ptr' before the call of 'l', which changes 'ptr' [weavec-safe:stale-borrow]}}
  void ptr_view_lme() { std::string_view v = (*ptr); auto l = [this] { set_ptr(); }; l(); use(v); } // expected-error {{'v' was taken from 'this object' before the call of 'l', which changes 'this object' [weavec-safe:stale-borrow]}}
  void ptr_view_run() { std::string_view v = (*ptr); run([this] { set_ptr(); }); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'run', which may call the lambda, which changes 'this object' [weavec-safe:stale-borrow]}}
  void ptr_view_rue() { std::string_view v = (*ptr); run([&] { (*ptr) = "zz"; }); use(v); } // expected-error {{'v' was taken from 'ptr' before the call to 'run', which may call the lambda, which changes 'ptr' [weavec-safe:stale-borrow]}}
  void ptr_view_inv() { std::string_view v = (*ptr); std::invoke(&Whole::set_ptr, *this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_ptr' may reach through its object [weavec-safe:stale-borrow]}}
  void ptr_view_inp() { std::string_view v = (*ptr); std::invoke(&Whole::set_ptr, this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_ptr' may reach through its object [weavec-safe:stale-borrow]}}
  void ptr_view_pmf() { std::string_view v = (*ptr); auto f = &Whole::set_ptr; (this->*f)(); use(v); } // expected-error {{'v' points into 'this object', which the call through a pointer to a member function may reach through 'this' [weavec-safe:stale-borrow]}}
  void ptr_view_fre() { std::string_view v = (*ptr); free_ptr(*this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'free_ptr' may reach through '*this' [weavec-safe:stale-borrow]}}
  void ptr_view_frp() { std::string_view v = (*ptr); freep_ptr(this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'freep_ptr' may reach through 'this' [weavec-safe:stale-borrow]}}
  void ptr_view_alg() { std::string_view v = (*ptr); for (int i : {1, 2}) { (void)i; } std::for_each(ints.begin(), ints.end(), [this](int) { set_ptr(); }); use(v); } // expected-error {{the lambda may change 'this object', which is passed with it [weavec-safe:call-alias]}} // expected-error {{'v' was taken from 'this object' before the call to 'for_each', which may call the lambda, which changes 'this object' [weavec-safe:stale-borrow]}}
  void ptr_view_fun() { std::string_view v = (*ptr); std::function<void()> f = [this] { set_ptr(); }; f(); use(v); } // expected-error {{'v' was taken from 'this object' before the call of 'f', which changes 'this object' [weavec-safe:stale-borrow]}}
  void ptr_view_nes() { std::string_view v = (*ptr); run([this] { run([this] { set_ptr(); }); }); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'run', which may call the lambda, which changes 'this object' [weavec-safe:stale-borrow]}}
  void ptr_view_sel() { std::string_view v = (*ptr); Whole &self = *this; self.set_ptr(); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_ptr' may reach through its object [weavec-safe:stale-borrow]}}
  void ptr_view_giv() { std::string_view v = (*ptr); clobber((*ptr)); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'clobber', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void ptr_view_vir() { std::string_view v = (*ptr); vset_ptr(); use(v); } // expected-error {{'v' points into 'this object', which the virtual call to 'vset_ptr' may reach through 'this' [weavec-safe:stale-borrow]}}
  void ptr_view_two() { std::string_view v = (*ptr); mid_ptr(); use(v); } // expected-error {{'v' points into 'this object', which the call to 'mid_ptr' may reach through its object [weavec-safe:stale-borrow]}}
  void ptr_view_dir_ok() { std::string_view v = (*ptr); other = "zz"; use(v); }
  void ptr_view_mem_ok() { std::string_view v = (*ptr); set_other(); use(v); }
  void ptr_view_lam_ok() { std::string_view v = (*ptr); [&] { other = "zz"; }(); use(v); }
  void ptr_view_lat_ok() { std::string_view v = (*ptr); auto l = [this] { other = "zz"; }; l(); use(v); }
  void ptr_view_lme_ok() { std::string_view v = (*ptr); auto l = [this] { set_other(); }; l(); use(v); }
  void ptr_view_run_ok() { std::string_view v = (*ptr); run([this] { set_other(); }); use(v); }
  void ptr_view_rue_ok() { std::string_view v = (*ptr); run([&] { other = "zz"; }); use(v); }
  void uni_view_dir() { std::string_view v = (*uni); (*uni) = "zz"; use(v); } // expected-error {{'v' points into 'uni', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void uni_view_mem() { std::string_view v = (*uni); set_uni(); use(v); } // expected-error {{'v' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_view_thi() { std::string_view v = (*uni); this->set_uni(); use(v); } // expected-error {{'v' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_view_lam() { std::string_view v = (*uni); [&] { (*uni) = "zz"; }(); use(v); } // expected-error {{'v' was taken from 'uni' before the call of the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_view_lat() { std::string_view v = (*uni); auto l = [this] { (*uni) = "zz"; }; l(); use(v); } // expected-error {{'v' was taken from 'uni' before the call of 'l', which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_view_lme() { std::string_view v = (*uni); auto l = [this] { set_uni(); }; l(); use(v); } // expected-error {{'v' was taken from 'uni' before the call of 'l', which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_view_run() { std::string_view v = (*uni); run([this] { set_uni(); }); use(v); } // expected-error {{'v' was taken from 'uni' before the call to 'run', which may call the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_view_rue() { std::string_view v = (*uni); run([&] { (*uni) = "zz"; }); use(v); } // expected-error {{'v' was taken from 'uni' before the call to 'run', which may call the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_view_inv() { std::string_view v = (*uni); std::invoke(&Whole::set_uni, *this); use(v); } // expected-error {{'v' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_view_inp() { std::string_view v = (*uni); std::invoke(&Whole::set_uni, this); use(v); } // expected-error {{'v' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_view_pmf() { std::string_view v = (*uni); auto f = &Whole::set_uni; (this->*f)(); use(v); } // expected-error {{'v' points into 'this object', which a call may have changed [weavec-safe:stale-borrow]}}
  void uni_view_fre() { std::string_view v = (*uni); free_uni(*this); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'free_uni', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void uni_view_frp() { std::string_view v = (*uni); freep_uni(this); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'freep_uni', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void uni_view_alg() { std::string_view v = (*uni); for (int i : {1, 2}) { (void)i; } std::for_each(ints.begin(), ints.end(), [this](int) { set_uni(); }); use(v); } // expected-error {{'v' was taken from 'uni' before the call to 'for_each', which may call the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_view_fun() { std::string_view v = (*uni); std::function<void()> f = [this] { set_uni(); }; f(); use(v); } // expected-error {{'v' was taken from 'uni' before the call of 'f', which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_view_nes() { std::string_view v = (*uni); run([this] { run([this] { set_uni(); }); }); use(v); } // expected-error {{'v' was taken from 'uni' before the call to 'run', which may call the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_view_sel() { std::string_view v = (*uni); Whole &self = *this; self.set_uni(); use(v); } // expected-error {{'v' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_view_giv() { std::string_view v = (*uni); clobber((*uni)); use(v); } // expected-error {{'v' was taken from 'uni' before the call to 'clobber', which may change what 'uni' owns [weavec-safe:stale-borrow]}}
  void uni_view_vir() { std::string_view v = (*uni); vset_uni(); use(v); } // expected-error {{'v' points into 'this object', which 'vset_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_view_two() { std::string_view v = (*uni); mid_uni(); use(v); } // expected-error {{'v' points into 'uni', which 'mid_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_view_dir_ok() { std::string_view v = (*uni); other = "zz"; use(v); }
  void uni_view_mem_ok() { std::string_view v = (*uni); set_other(); use(v); }
  void uni_view_lam_ok() { std::string_view v = (*uni); [&] { other = "zz"; }(); use(v); }
  void uni_view_lat_ok() { std::string_view v = (*uni); auto l = [this] { other = "zz"; }; l(); use(v); }
  void uni_view_lme_ok() { std::string_view v = (*uni); auto l = [this] { set_other(); }; l(); use(v); }
  void uni_view_run_ok() { std::string_view v = (*uni); run([this] { set_other(); }); use(v); }
  void uni_view_rue_ok() { std::string_view v = (*uni); run([&] { other = "zz"; }); use(v); }
  void uni_elem_dir() { const char &c = (*uni)[0]; (*uni) = "zz"; use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'uni', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_mem() { const char &c = (*uni)[0]; set_uni(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_thi() { const char &c = (*uni)[0]; this->set_uni(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_lam() { const char &c = (*uni)[0]; [&] { (*uni) = "zz"; }(); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call of the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_elem_lat() { const char &c = (*uni)[0]; auto l = [this] { (*uni) = "zz"; }; l(); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call of 'l', which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_elem_lme() { const char &c = (*uni)[0]; auto l = [this] { set_uni(); }; l(); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call of 'l', which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_elem_run() { const char &c = (*uni)[0]; run([this] { set_uni(); }); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call to 'run', which may call the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_elem_rue() { const char &c = (*uni)[0]; run([&] { (*uni) = "zz"; }); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call to 'run', which may call the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_elem_inv() { const char &c = (*uni)[0]; std::invoke(&Whole::set_uni, *this); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_inp() { const char &c = (*uni)[0]; std::invoke(&Whole::set_uni, this); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_pmf() { const char &c = (*uni)[0]; auto f = &Whole::set_uni; (this->*f)(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'this object', which a call may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_fre() { const char &c = (*uni)[0]; free_uni(*this); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'this object' before the call to 'free_uni', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void uni_elem_frp() { const char &c = (*uni)[0]; freep_uni(this); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'this object' before the call to 'freep_uni', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void uni_elem_alg() { const char &c = (*uni)[0]; for (int i : {1, 2}) { (void)i; } std::for_each(ints.begin(), ints.end(), [this](int) { set_uni(); }); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call to 'for_each', which may call the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_elem_fun() { const char &c = (*uni)[0]; std::function<void()> f = [this] { set_uni(); }; f(); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call of 'f', which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_elem_nes() { const char &c = (*uni)[0]; run([this] { run([this] { set_uni(); }); }); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call to 'run', which may call the lambda, which changes 'uni' [weavec-safe:stale-borrow]}}
  void uni_elem_sel() { const char &c = (*uni)[0]; Whole &self = *this; self.set_uni(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'uni', which 'set_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_giv() { const char &c = (*uni)[0]; clobber((*uni)); use(std::string_view(&c, 1)); } // expected-error {{'c' was taken from 'uni' before the call to 'clobber', which may change what 'uni' owns [weavec-safe:stale-borrow]}}
  void uni_elem_vir() { const char &c = (*uni)[0]; vset_uni(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'this object', which 'vset_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_two() { const char &c = (*uni)[0]; mid_uni(); use(std::string_view(&c, 1)); } // expected-error {{'c' points into 'uni', which 'mid_uni' may have changed [weavec-safe:stale-borrow]}}
  void uni_elem_dir_ok() { const char &c = (*uni)[0]; other = "zz"; use(std::string_view(&c, 1)); }
  void uni_elem_mem_ok() { const char &c = (*uni)[0]; set_other(); use(std::string_view(&c, 1)); }
  void uni_elem_lam_ok() { const char &c = (*uni)[0]; [&] { other = "zz"; }(); use(std::string_view(&c, 1)); }
  void uni_elem_lat_ok() { const char &c = (*uni)[0]; auto l = [this] { other = "zz"; }; l(); use(std::string_view(&c, 1)); }
  void uni_elem_lme_ok() { const char &c = (*uni)[0]; auto l = [this] { set_other(); }; l(); use(std::string_view(&c, 1)); }
  void uni_elem_run_ok() { const char &c = (*uni)[0]; run([this] { set_other(); }); use(std::string_view(&c, 1)); }
  void uni_elem_rue_ok() { const char &c = (*uni)[0]; run([&] { other = "zz"; }); use(std::string_view(&c, 1)); }
  void opt_view_dir() { std::string_view v = (*opt); (*opt) = "zz"; use(v); } // expected-error {{'v' points into 'opt', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void opt_view_mem() { std::string_view v = (*opt); set_opt(); use(v); } // expected-error {{'v' points into 'opt', which 'set_opt' may have changed [weavec-safe:stale-borrow]}}
  void opt_view_thi() { std::string_view v = (*opt); this->set_opt(); use(v); } // expected-error {{'v' points into 'opt', which 'set_opt' may have changed [weavec-safe:stale-borrow]}}
  void opt_view_lam() { std::string_view v = (*opt); [&] { (*opt) = "zz"; }(); use(v); } // expected-error {{'v' was taken from 'opt' before the call of the lambda, which changes 'opt' [weavec-safe:stale-borrow]}}
  void opt_view_lat() { std::string_view v = (*opt); auto l = [this] { (*opt) = "zz"; }; l(); use(v); } // expected-error {{'v' was taken from 'opt' before the call of 'l', which changes 'opt' [weavec-safe:stale-borrow]}}
  void opt_view_lme() { std::string_view v = (*opt); auto l = [this] { set_opt(); }; l(); use(v); } // expected-error {{'v' was taken from 'opt' before the call of 'l', which changes 'opt' [weavec-safe:stale-borrow]}}
  void opt_view_run() { std::string_view v = (*opt); run([this] { set_opt(); }); use(v); } // expected-error {{'v' was taken from 'opt' before the call to 'run', which may call the lambda, which changes 'opt' [weavec-safe:stale-borrow]}}
  void opt_view_rue() { std::string_view v = (*opt); run([&] { (*opt) = "zz"; }); use(v); } // expected-error {{'v' was taken from 'opt' before the call to 'run', which may call the lambda, which changes 'opt' [weavec-safe:stale-borrow]}}
  void opt_view_inv() { std::string_view v = (*opt); std::invoke(&Whole::set_opt, *this); use(v); } // expected-error {{'v' points into 'opt', which 'set_opt' may have changed [weavec-safe:stale-borrow]}}
  void opt_view_inp() { std::string_view v = (*opt); std::invoke(&Whole::set_opt, this); use(v); } // expected-error {{'v' points into 'opt', which 'set_opt' may have changed [weavec-safe:stale-borrow]}}
  void opt_view_pmf() { std::string_view v = (*opt); auto f = &Whole::set_opt; (this->*f)(); use(v); } // expected-error {{'v' points into 'this object', which a call may have changed [weavec-safe:stale-borrow]}}
  void opt_view_fre() { std::string_view v = (*opt); free_opt(*this); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'free_opt', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void opt_view_frp() { std::string_view v = (*opt); freep_opt(this); use(v); } // expected-error {{'v' was taken from 'this object' before the call to 'freep_opt', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
  void opt_view_alg() { std::string_view v = (*opt); for (int i : {1, 2}) { (void)i; } std::for_each(ints.begin(), ints.end(), [this](int) { set_opt(); }); use(v); } // expected-error {{'v' was taken from 'opt' before the call to 'for_each', which may call the lambda, which changes 'opt' [weavec-safe:stale-borrow]}}
  void opt_view_fun() { std::string_view v = (*opt); std::function<void()> f = [this] { set_opt(); }; f(); use(v); } // expected-error {{'v' was taken from 'opt' before the call of 'f', which changes 'opt' [weavec-safe:stale-borrow]}}
  void opt_view_nes() { std::string_view v = (*opt); run([this] { run([this] { set_opt(); }); }); use(v); } // expected-error {{'v' was taken from 'opt' before the call to 'run', which may call the lambda, which changes 'opt' [weavec-safe:stale-borrow]}}
  void opt_view_sel() { std::string_view v = (*opt); Whole &self = *this; self.set_opt(); use(v); } // expected-error {{'v' points into 'opt', which 'set_opt' may have changed [weavec-safe:stale-borrow]}}
  void opt_view_giv() { std::string_view v = (*opt); clobber((*opt)); use(v); } // expected-error {{'v' was taken from 'opt' before the call to 'clobber', which may change what 'opt' owns [weavec-safe:stale-borrow]}}
  void opt_view_vir() { std::string_view v = (*opt); vset_opt(); use(v); } // expected-error {{'v' points into 'this object', which 'vset_opt' may have changed [weavec-safe:stale-borrow]}}
  void opt_view_two() { std::string_view v = (*opt); mid_opt(); use(v); } // expected-error {{'v' points into 'opt', which 'mid_opt' may have changed [weavec-safe:stale-borrow]}}
  void opt_view_dir_ok() { std::string_view v = (*opt); other = "zz"; use(v); }
  void opt_view_mem_ok() { std::string_view v = (*opt); set_other(); use(v); }
  void opt_view_lam_ok() { std::string_view v = (*opt); [&] { other = "zz"; }(); use(v); }
  void opt_view_lat_ok() { std::string_view v = (*opt); auto l = [this] { other = "zz"; }; l(); use(v); }
  void opt_view_lme_ok() { std::string_view v = (*opt); auto l = [this] { set_other(); }; l(); use(v); }
  void opt_view_run_ok() { std::string_view v = (*opt); run([this] { set_other(); }); use(v); }
  void opt_view_rue_ok() { std::string_view v = (*opt); run([&] { other = "zz"; }); use(v); }
  void inr_view_dir() { std::string_view v = inr.s; inr.s = "zz"; use(v); } // expected-error {{'v' points into 'inr', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void inr_view_mem() { std::string_view v = inr.s; set_inr(); use(v); } // expected-error {{'v' points into 'inr', which the call to 'set_inr' may reach through its object [weavec-safe:stale-borrow]}}
  void inr_view_thi() { std::string_view v = inr.s; this->set_inr(); use(v); } // expected-error {{'v' points into 'inr', which the call to 'set_inr' may reach through its object [weavec-safe:stale-borrow]}}
  void inr_view_lam() { std::string_view v = inr.s; [&] { inr.s = "zz"; }(); use(v); } // expected-error {{'v' was taken from 'inr' before the call of the lambda, which changes 'inr' [weavec-safe:stale-borrow]}}
  void inr_view_lat() { std::string_view v = inr.s; auto l = [this] { inr.s = "zz"; }; l(); use(v); } // expected-error {{'v' was taken from 'inr' before the call of 'l', which changes 'inr' [weavec-safe:stale-borrow]}}
  void inr_view_lme() { std::string_view v = inr.s; auto l = [this] { set_inr(); }; l(); use(v); } // expected-error {{'v' was taken from 'inr' before the call of 'l', which changes 'inr' [weavec-safe:stale-borrow]}}
  void inr_view_run() { std::string_view v = inr.s; run([this] { set_inr(); }); use(v); } // expected-error {{'v' was taken from 'inr' before the call to 'run', which may call the lambda, which changes 'inr' [weavec-safe:stale-borrow]}}
  void inr_view_rue() { std::string_view v = inr.s; run([&] { inr.s = "zz"; }); use(v); } // expected-error {{'v' was taken from 'inr' before the call to 'run', which may call the lambda, which changes 'inr' [weavec-safe:stale-borrow]}}
  void inr_view_inv() { std::string_view v = inr.s; std::invoke(&Whole::set_inr, *this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_inr' may reach through its object [weavec-safe:stale-borrow]}}
  void inr_view_inp() { std::string_view v = inr.s; std::invoke(&Whole::set_inr, this); use(v); } // expected-error {{'v' points into 'inr', which the call to 'set_inr' may reach through its object [weavec-safe:stale-borrow]}}
  void inr_view_pmf() { std::string_view v = inr.s; auto f = &Whole::set_inr; (this->*f)(); use(v); } // expected-error {{'v' points into 'this object', which the call through a pointer to a member function may reach through 'this' [weavec-safe:stale-borrow]}}
  void inr_view_fre() { std::string_view v = inr.s; free_inr(*this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'free_inr' may reach through '*this' [weavec-safe:stale-borrow]}}
  void inr_view_frp() { std::string_view v = inr.s; freep_inr(this); use(v); } // expected-error {{'v' points into 'this object', which the call to 'freep_inr' may reach through 'this' [weavec-safe:stale-borrow]}}
  void inr_view_alg() { std::string_view v = inr.s; for (int i : {1, 2}) { (void)i; } std::for_each(ints.begin(), ints.end(), [this](int) { set_inr(); }); use(v); } // expected-error {{'v' was taken from 'inr' before the call to 'for_each', which may call the lambda, which changes 'inr' [weavec-safe:stale-borrow]}}
  void inr_view_fun() { std::string_view v = inr.s; std::function<void()> f = [this] { set_inr(); }; f(); use(v); } // expected-error {{'v' was taken from 'inr' before the call of 'f', which changes 'inr' [weavec-safe:stale-borrow]}}
  void inr_view_nes() { std::string_view v = inr.s; run([this] { run([this] { set_inr(); }); }); use(v); } // expected-error {{'v' was taken from 'inr' before the call to 'run', which may call the lambda, which changes 'inr' [weavec-safe:stale-borrow]}}
  void inr_view_sel() { std::string_view v = inr.s; Whole &self = *this; self.set_inr(); use(v); } // expected-error {{'v' points into 'this object', which the call to 'set_inr' may reach through its object [weavec-safe:stale-borrow]}}
  void inr_view_giv() { std::string_view v = inr.s; clobber(inr.s); use(v); } // expected-error {{'v' was taken from 'inr' before the call to 'clobber', which may change what 'inr' owns [weavec-safe:stale-borrow]}}
  void inr_view_vir() { std::string_view v = inr.s; vset_inr(); use(v); } // expected-error {{'v' points into 'this object', which the virtual call to 'vset_inr' may reach through 'this' [weavec-safe:stale-borrow]}}
  void inr_view_two() { std::string_view v = inr.s; mid_inr(); use(v); } // expected-error {{'v' points into 'inr', which the call to 'mid_inr' may reach through its object [weavec-safe:stale-borrow]}}
  void inr_view_dir_ok() { std::string_view v = inr.s; other = "zz"; use(v); }
  void inr_view_mem_ok() { std::string_view v = inr.s; set_other(); use(v); }
  void inr_view_lam_ok() { std::string_view v = inr.s; [&] { other = "zz"; }(); use(v); }
  void inr_view_lat_ok() { std::string_view v = inr.s; auto l = [this] { other = "zz"; }; l(); use(v); }
  void inr_view_lme_ok() { std::string_view v = inr.s; auto l = [this] { set_other(); }; l(); use(v); }
  void inr_view_run_ok() { std::string_view v = inr.s; run([this] { set_other(); }); use(v); }
  void inr_view_rue_ok() { std::string_view v = inr.s; run([&] { other = "zz"; }); use(v); }
};
void Whole::free_own(Whole &c) { c.own = "q"; } void Whole::freep_own(Whole *c) { c->own = "q"; }
void Whole::free_ref(Whole &c) { c.ref = "q"; } void Whole::freep_ref(Whole *c) { c->ref = "q"; }
void Whole::free_ptr(Whole &c) { (*c.ptr) = "q"; } void Whole::freep_ptr(Whole *c) { (*c->ptr) = "q"; }
void Whole::free_uni(Whole &c) { (*c.uni) = "q"; } void Whole::freep_uni(Whole *c) { (*c->uni) = "q"; }
void Whole::free_opt(Whole &c) { (*c.opt) = "q"; } void Whole::freep_opt(Whole *c) { (*c->opt) = "q"; }
void Whole::free_vec(Whole &c) { c.vec[0] = "q"; } void Whole::freep_vec(Whole *c) { c->vec[0] = "q"; }
void Whole::free_map_(Whole &c) { c.map_.at(0) = "q"; } void Whole::freep_map_(Whole *c) { c->map_.at(0) = "q"; }
void Whole::free_arr(Whole &c) { c.arr[0] = "q"; } void Whole::freep_arr(Whole *c) { c->arr[0] = "q"; }
void Whole::free_in_(Whole &c) { c.in_.s = "q"; } void Whole::freep_in_(Whole *c) { c->in_.s = "q"; }
void Whole::free_inr(Whole &c) { c.inr.s = "q"; } void Whole::freep_inr(Whole *c) { c->inr.s = "q"; }
void Whole::free_bas(Whole &c) { c.bas = "q"; } void Whole::freep_bas(Whole *c) { c->bas = "q"; }

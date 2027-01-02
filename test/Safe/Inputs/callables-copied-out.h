// For cxx-callables-copied-out.cpp (RFC 0053 amendment 236).
#pragma once
#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
using F = std::function<void()>;
struct O { std::string name; F on; std::vector<F> all; };
void s1(O &a, O &b); void s2(O &a, O &b); void s3(O &a, O &b); void s4(O &a, O &b); void s5(O &a, O &b);
void s6(O &a, O &b); void s7(O &a, O &b); void s8(O &a, O &b); void s9(O &a, O &b); void s10(O &a, O &b);
void s11(O &a, O &b); void s12(const O &a, std::vector<O> &b); void s13(const O &a, std::vector<F> &b);
F s14(const O &a); void s15(const O &a, F &b); void s16(const std::vector<O> &a, std::vector<F> &b);
void s17(O &a, O &b); void s18(O &a); void s19(O &a, std::optional<O> &b); void s20(O &a, O *b);
class K { public:
  void k1(O &a); void k2(O &a); void k3(O &a); void k4(O &a); void k5(O &a); void k6(O &a); void k7(const O &a); void k8(const O &a);
private: O o_; std::vector<F> v_; std::optional<O> m_; };
void t1(O &a, O &b); void t2(O &a, O &b); void t3(O &a, O &b); void t4(std::vector<O> &a, O &b); O t5(O &a, O &b);
void t1(const O &a); void t2(const O &a, std::vector<O> &b); void t3(const O &a, O &b); std::vector<O> t4(const O &a);
void t5(const O &a, std::vector<O> &b); void t6(const std::vector<O> &a, std::vector<O> &b);
class T { public: void t1(const O &a); void t2(const O &a); void t3(const O &a); private: std::vector<O> all_; };

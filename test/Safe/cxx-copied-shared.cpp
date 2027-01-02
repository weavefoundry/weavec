// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 167: a library class with one base and no member of its own
// (libstdc++'s std::shared_ptr) is no std::tuple: an object made with a copy of
// one is no borrow of where that was read.
// expected-no-diagnostics
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>
struct Value;
class Environment;
using EnvironmentPtr = std::shared_ptr<Environment>;
class Function { public: virtual ~Function() = default; virtual int n() const = 0; };
struct Value { std::shared_ptr<const Function> f; std::string s; };
class Environment {
public:
  explicit Environment(EnvironmentPtr parent) : parent_(std::move(parent)) {}
  void declare(std::string_view name, Value value) { const std::lock_guard lock(mutex_); variables_.insert_or_assign(std::string(name), std::move(value)); }
private:
  mutable std::shared_mutex mutex_;
  std::map<std::string, Value> variables_;
  const EnvironmentPtr parent_;
};
class Tree final : public Function {
public:
  Tree(EnvironmentPtr e, const std::vector<std::string> &d) : closure_(std::move(e)), decl_(d) {}
  const EnvironmentPtr &closure() const { return closure_; }
  const std::vector<std::string> &decl() const { return decl_; }
  int n() const override { return 1; }
private:
  EnvironmentPtr closure_;
  const std::vector<std::string> decl_;
};
void call(const Value &callee, std::vector<Value> args) {
  const auto &tree = dynamic_cast<const Tree &>(*callee.f);
  const auto &decl = tree.decl();
  auto env = std::make_shared<Environment>(tree.closure());
  for (std::size_t i = 0; i < args.size(); ++i) env->declare(decl[i], std::move(args[i]));
}

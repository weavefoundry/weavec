// RFC 0053, amendment 115: a container that is given a range of views copies
// them: they point where they did, not into the range.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
struct Step {
  std::vector<std::string_view> args;
};
std::size_t total(const std::vector<std::string> &queued) {
  std::vector<Step> steps;
  std::vector<std::string_view> wanted;
  for (const std::string &each : queued) {
    Step step{{each}};
    wanted.insert(wanted.end(), step.args.begin(), step.args.end());
    steps.push_back(std::move(step));
  }
  std::size_t size = steps.size();
  for (const std::string_view each : wanted)
    size += each.size();
  return size;
}
std::size_t assigned(const std::string &each) {
  std::vector<std::string_view> wanted;
  {
    const Step step{{each}};
    wanted.assign(step.args.begin(), step.args.end());
  }
  return wanted.size();
}
std::size_t made(const std::string &each) {
  std::vector<std::string_view> wanted;
  {
    const std::vector<std::string_view> args{each};
    std::vector<std::string_view> copy(args.begin(), args.end());
    wanted = std::move(copy);
  }
  return wanted.size();
}
std::size_t pointers(const char *each) {
  std::vector<const char *> wanted;
  {
    const std::vector<const char *> args{each};
    wanted.insert(wanted.end(), args.data(), args.data() + args.size());
  }
  return wanted.size();
}
// The views point into a local, are made of what the range owns, or are the
// place of an element itself.
std::size_t local(const std::string &each) {
  std::vector<std::string_view> wanted;
  {
    const std::string own = each;
    const Step step{{own}};
    wanted.insert(wanted.end(), step.args.begin(), step.args.end());
  }
  return wanted.size(); // expected-error {{'wanted' points into 'own', whose lifetime has ended}}
}
std::size_t strings(const std::string &each) {
  std::vector<std::string_view> wanted;
  {
    const std::vector<std::string> args{each};
    wanted.insert(wanted.end(), args.begin(), args.end());
  }
  return wanted.size(); // expected-error {{'wanted' points into 'args', whose lifetime has ended}}
}
std::size_t references(const std::string &each) {
  std::vector<std::reference_wrapper<std::string_view>> wanted;
  {
    std::vector<std::string_view> args{each};
    wanted.insert(wanted.end(), args.begin(), args.end());
  }
  return wanted.size(); // expected-error {{'wanted' points into 'args', whose lifetime has ended}}
}
std::size_t places(const std::string &each) {
  std::vector<std::vector<std::string_view>::iterator> wanted;
  {
    std::vector<std::string_view> args{each};
    wanted.push_back(args.begin());
  }
  return wanted.size(); // expected-error {{'wanted' points into 'args', whose lifetime has ended}}
}

// RFC 0053 amendment 85: callables that captured by reference, kept by locals:
// a recursive one, a table, jobs moved between containers, in each build.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t 2>&1 | FileCheck %s
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

struct Node {
  int value = 0;
  std::vector<Node> kids;
};

struct Job {
  std::string name;
  std::function<void()> run;
};

static std::vector<int> flatten(const Node &root) {
  std::vector<int> out;
  std::function<void(const Node &)> walk = [&](const Node &node) {
    out.push_back(node.value);
    for (const Node &kid : node.kids)
      walk(kid);
  };
  walk(root);
  return out;
}

static void runAll(const std::vector<Job> &jobs) {
  for (const Job &job : jobs) {
    std::printf("%s ", job.name.c_str());
    job.run();
  }
}

int main() {
  // CHECK: 1 2 3 4
  for (int value : flatten({1, {{2, {{3, {}}}}, {4, {}}}}))
    std::printf("%d ", value);
  std::puts("");

  std::string text;
  std::map<std::string, std::function<void(const std::string &)>> commands;
  commands["add"] = [&](const std::string &word) { text += word; };
  commands["clear"] = [&](const std::string &) { text.clear(); };
  commands["say"] = [&text](const std::string &end) {
    std::printf("%s%s\n", text.c_str(), end.c_str());
  };
  // CHECK: a longer string than a small buffer holds!
  // CHECK-NEXT: ?
  for (const auto &[name, word] :
       {std::pair<std::string, std::string>{
            "add", "a longer string than a small buffer holds"},
        {"say", "!"},
        {"clear", ""},
        {"say", "?"}})
    if (auto it = commands.find(name); it != commands.end())
      it->second(word);

  int ran = 0;
  std::vector<Job> jobs;
  std::vector<Job> later;
  jobs.push_back({"first", [&] {
                    ++ran;
                    later.push_back({"added", [] { std::printf("+ "); }});
                  }});
  later.push_back({"later", [&ran] { ran += 10; }});
  jobs.push_back({"second", [&ran] { ran += 100; }});
  // CHECK-NEXT: first second later added + 111
  runAll(jobs);
  std::swap(jobs, later);
  runAll(jobs);
  std::printf("%d\n", ran);
  // CHECK-NOT: weavec.proven
}

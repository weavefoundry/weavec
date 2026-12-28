// RFC 0053, amendment 160: a loop over owners that changes what they own says
// 'auto &', which the note says where the loop's variable says 'const'.
// RUN: not %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s
#include <memory>
#include <vector>

struct Client {
  std::vector<int> servers;
  void set_servers(std::vector<int> s) { servers = std::move(s); }
};
class Cluster {
 public:
  void announce(const std::vector<int>& servers) {
    for (const auto& client : clients_) client->set_servers(servers);  // rejected
  }

 private:
  std::vector<std::unique_ptr<Client>> clients_;
};
// CHECK: error: 'client' is 'const' here, and what it points to is written [weavec-safe:owner-path]
// CHECK: note: declare 'client' without 'const' ('auto &client'); to only read it, take it as 'const'

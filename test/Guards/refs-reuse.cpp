// RFC 0058 in safe C++: the summary's program. A request keeps a pointer to
// its session, which a table of std::unique_ptr owns; the session is closed
// and another opened. In the fast build the stale reference reads its own
// dead session, zeroed, and the new session is untouched; the checked
// build stops at the read.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t.fast
// RUN: %t.fast | FileCheck %s --check-prefix=FAST
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=FULL
#include <cstdio>
#include <memory>
#include <vector>

struct Session {
  long id = 0;
  long admin = 0;
  long balance = 0;
};

struct Request {
  Session *session = nullptr; // a reference: not an owner, not a view
  long amount = 0;
};

class Server {
public:
  void open(long id, long admin, long balance) {
    auto made = std::make_unique<Session>();
    made->id = id;
    made->admin = admin;
    made->balance = balance;
    sessions.push_back(std::move(made));
  }
  void close(long id) {
    for (std::size_t i = 0; i < sessions.size(); ++i) {
      if (sessions[i]->id == id) {
        sessions.erase(sessions.begin() + static_cast<std::ptrdiff_t>(i));
        return;
      }
    }
  }
  void queue(long id, long amount) {
    for (std::unique_ptr<Session> &held : sessions) {
      if (held->id == id) {
        Request request;
        request.session = held.get();
        request.amount = amount;
        pending.push_back(request);
        return;
      }
    }
  }
  __attribute__((noinline)) void run() {
    for (const Request &request : pending) {
      Session *session = request.session;
      // FULL: heap-use-after-free at {{.*}}refs-reuse.cpp:[[@LINE+1]]:{{[0-9]+}}: read of 8 bytes
      std::printf("withdraw %ld as %ld (admin %ld): balance %ld\n", request.amount, session->id,
                  session->admin, session->balance);
      session->balance -= request.amount;
    }
    pending.clear();
  }
  void show() const {
    for (const std::unique_ptr<Session> &held : sessions)
      std::printf("session %ld: admin %ld, balance %ld\n", held->id, held->admin, held->balance);
  }

private:
  std::vector<std::unique_ptr<Session>> sessions;
  std::vector<Request> pending;
};

int main() {
  Server server;
  server.open(1, 0, 10);
  server.queue(1, 500);
  server.close(1);
  server.open(2, 1, 1000000);
  // FAST: withdraw 500 as 0 (admin 0): balance 0
  server.run();
  // FAST-NEXT: session 2: admin 1, balance 1000000
  server.show();
  return 0;
}

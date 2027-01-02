// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

// RFC 0052, amendment 26: an object returned by value whose members name
// nothing that the object it came from owns, but that object itself, refers to
// it, and a change of it ends no borrow.

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <weavec.h>

class Server;
class Session {
public:
  ~Session();
  void submit(std::string sql);

private:
  friend class Server;
  explicit Session(Server &server) : server_(server) {}
  Server &server_;
};
class Server {
public:
  Session connect();
  void change();

private:
  int sessions_ = 0;
  std::vector<std::string> jobs_;
};

void two(Server &server) {
  Session first = server.connect();
  Session second = server.connect();
  first.submit("a");
  second.submit("b");
}
void changed(Server &server) {
  Session first = server.connect();
  server.change();
  first.submit("a");
}

// The server itself must live as long.
Session returned() {
  Server server;
  return server.connect(); // expected-error {{what is returned points into 'server', which does not outlive the function [weavec-safe:escape]}}
}
void ended() {
  std::optional<Session> session;
  {
    Server server;
    session.emplace(server.connect());
  }
  session->submit("a"); // expected-error {{'session' points into 'server', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void element(std::vector<Server> &servers) {
  Session session = servers[0].connect();
  servers.push_back(Server());
  session.submit("a"); // expected-error {{'session' points into 'servers', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
void released() {
  auto server = std::make_unique<Server>();
  Session session = server->connect();
  server.reset();
  session.submit("a"); // expected-error {{'session' points into 'server', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}

// One that could name something in the server points into it.
class Job {
public:
  ~Job();
  void run();

private:
  friend class Queue;
  Job(class Queue &queue, std::string &text) : queue_(queue), text_(text) {}
  Queue &queue_;
  std::string &text_;
};
class Queue {
public:
  Job next();
  void change();

private:
  std::vector<std::string> jobs_;
};
void run(Queue &queue) {
  Job job = queue.next();
  queue.change();
  job.run(); // expected-error {{'job' points into 'queue', which 'change' may have changed [weavec-safe:stale-borrow]}}
}

// One of an aliased class, beside a pointer to something else.
struct Literal {
  int value = 0;
};
class Prepared;
class WEAVEC_ALIASED Database {
public:
  Prepared prepare();
  int query();

private:
  std::vector<int> rows_;
};
class Prepared {
public:
  explicit Prepared(Database &database) : database_(database) {}
  int execute() { return database_.query(); }

private:
  Database &database_;
  std::vector<Literal *> parameters_;
};
int prepared() {
  Database database;
  Prepared find = database.prepare();
  return database.query() + find.execute();
}

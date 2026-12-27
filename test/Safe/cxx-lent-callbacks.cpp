// RFC 0053, amendment 139: an object that keeps no callable keeps nothing of a
// `std::function` that one of its functions is given by reference, a default
// argument too: that function can only call it, and gets a number or nothing.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s


#include <functional>
#include <string>
#include <string_view>
#include <vector>
struct Socket {
  int fd = -1;
};
class Client {
public:
  int wait(int id, const std::function<void(int)> &observer = {});
  int ask(const std::function<const Socket &()> &pick);
  int fill(const std::function<void(std::vector<const Socket *> &)> &pick);

private:
  const Socket *socket_ = nullptr;
};
int twice() {
  Client client;
  int seen = 0;
  const int first = client.wait(1);
  const int second = client.wait(2, [&seen](int id) { seen = id; });
  return first + second + client.wait(3) + seen;
}
int picked() {
  Client client;
  int first = 0;
  {
    const Socket other;
    first = client.ask([&other]() -> const Socket & { return other; });
  }
  return first + client.wait(2); // expected-error {{'client' points into 'other', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
class Keeper {
public:
  explicit Keeper(const Socket &socket) : socket_(socket) {}
  void on(const std::function<void(int)> &observer);
  void run() const;

private:
  const Socket &socket_;
  std::function<void(int)> observer_;
};
void kept(const Socket &socket) {
  Keeper keeper(socket);
  {
    int seen = 0;
    keeper.on([&seen](int id) { seen = id; });
  }
  keeper.run(); // expected-error {{'keeper' points into 'seen', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

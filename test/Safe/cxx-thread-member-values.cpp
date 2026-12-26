// RFC 0046 §7 (amendment): a thread or future kept in a member asks something
// of the class only if what it runs is given `this`.
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <future>
#include <thread>

int serve(int port);
class Running {
public:
  explicit Running(int port) : port_(port) {
    done_ = std::async(std::launch::async, [port] { return serve(port); });
  }
  Running(const Running &) = delete;
  Running &operator=(const Running &) = delete;
  int wait() { return done_.get(); }
  int port() const { return port_; }

private:
  int port_;
  std::future<int> done_;
};

class Shared {
public:
  explicit Shared(int port) : port_(port) {
    done_ = std::async(std::launch::async, [this] { return serve(port_); }); // expected-error {{'this' is shared with the thread in 'done_', and 'Shared' is not safe to share [weavec-safe:thread-share]}}
  }
  void again() {
    done_ = std::async(std::launch::async, serve, std::ref(port_)); // expected-error {{'this' is shared with the thread in 'done_', and 'Shared' is not safe to share [weavec-safe:thread-share]}} expected-error {{'this->done_' would point into 'port_', a part of the same object [weavec-safe:escape]}}
  }
  Shared(const Shared &) = delete;
  Shared &operator=(const Shared &) = delete;

private:
  int port_;
  std::future<int> done_;
};

class Early {
public:
  Early() {
    worker_ = std::jthread([&count = count_] { (void)serve(count); }); // expected-error {{the thread in 'worker_' uses 'this', and 'count_' is destroyed before it is joined [weavec-safe:escape]}}
  }
  Early(const Early &) = delete;
  Early &operator=(const Early &) = delete;

private:
  std::jthread worker_;
  const int count_ = 1;
};

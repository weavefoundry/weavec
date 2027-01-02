// RFC 0054, amendment 38: `epoll` in Safe C++. The union that the system gives
// back is used by its integers, and is written by a call; a pointer is never
// read from it.
// UNSUPPORTED: host-darwin
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <array>
#include <span>
#include <sys/epoll.h>
#include <vector>
#include <weavec.h>

int watch(int epoll, int fd) {
  epoll_event event{};
  event.events = EPOLLIN;
  event.data.fd = fd;
  return ::epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &event);
}
int ready(int epoll) {
  std::array<epoll_event, 64> events;
  const int count = ::epoll_wait(epoll, events.data(), 64, -1);
  return count > 0 ? events[0].data.fd : -1;
}

class Poller {
public:
  std::span<const epoll_event> wait(int timeout) {
    const int count = ::epoll_wait(
        fd_, events_.data(), static_cast<int>(events_.size()), timeout);
    return std::span<const epoll_event>(events_).first(
        count < 0 ? 0 : static_cast<std::size_t>(count));
  }

private:
  int fd_ = -1;
  std::vector<epoll_event> events_{64};
};
struct Connection {
  int bytes = 0;
};
int serve(Poller &poller, std::vector<Connection> &connections) {
  int bytes = 0;
  for (const epoll_event &event : poller.wait(100))
    bytes += connections.at(event.data.u64).bytes;
  return bytes;
}

void store(epoll_event &event, Connection *WEAVEC_ESCAPES connection) {
  event.data.ptr = connection;
}
void *load(const epoll_event &event) {
  return event.data.ptr; // expected-error {{reading union member 'ptr' may reinterpret another member's bytes as a pointer}}
}
void *&slot(epoll_event &event) {
  return event.data.ptr; // expected-error {{reading union member 'ptr' may reinterpret another member's bytes as a pointer}}
}

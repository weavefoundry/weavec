// RFC 0054, amendment 38: a system header's union has no tag. Its integers are
// used as any other's; a pointer is stored in it and never read back.
// UNSUPPORTED: host-darwin
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify %s
#include <net/if.h>
#include <signal.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <weavec.h>

int watch(int epoll, int fd) {
  struct epoll_event event = {0};
  event.events = EPOLLIN;
  event.data.fd = fd;
  return epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &event);
}
int ready(int epoll) {
  struct epoll_event events[64];
  int count = epoll_wait(epoll, events, 64, -1);
  return count > 0 ? events[0].data.fd : -1;
}
struct connection {
  int fd;
};
int watch_object(int epoll, struct connection *WEAVEC_ESCAPES c) {
  struct epoll_event event = {.events = EPOLLIN};
  event.data.ptr = c;
  return epoll_ctl(epoll, EPOLL_CTL_ADD, c->fd, &event);
}
struct connection *ready_object(int epoll) {
  struct epoll_event event;
  if (epoll_wait(epoll, &event, 1, -1) != 1)
    return NULL;
  return event.data.ptr; // expected-error {{reading union member 'ptr' may reinterpret another member's bytes as a pointer}} expected-note {{keep the objects in an array or a table, and store the index of one in 'u64', which holds no pointer}} expected-note {{explains this rule}}
}

int sent(pid_t pid, int value) {
  union sigval v;
  v.sival_int = value;
  return sigqueue(pid, SIGUSR1, v);
}

// An interface's flags.
int is_up(int s) {
  struct ifreq request;
  memset(&request, 0, sizeof request);
  strncpy(request.ifr_name, "lo", IFNAMSIZ - 1);
  return ioctl(s, SIOCGIFFLAGS, &request) == 0 && (request.ifr_flags & IFF_UP);
}

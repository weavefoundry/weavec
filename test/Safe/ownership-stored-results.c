// What the library stores behind a pointer is there with some results only
// (`asprintf(&p, …) < 0`), and may have a function of its own that releases it
// (`freeaddrinfo`). `realpath(path, NULL)` returns a block of its own (RFC
// 0043, amendment 166).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#define _GNU_SOURCE
#include <dirent.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#include <weavec.h>

int printed(int n) {
  char *p;
  if (asprintf(&p, "%d", n) < 0)
    return -1;
  puts(p);
  free(p);
  return 0;
}

int printedLater(int n) {
  char *p = NULL;
  int length = asprintf(&p, "%d", n);
  if (length == -1)
    return -1;
  puts(p);
  return length; // expected-error {{returning while 'p' may still own its block [weavec-safe:owner-leak]}}
}

int aligned(void) {
  void *p;
  if (posix_memalign(&p, 16, 64) != 0)
    return -1;
  free(p);
  return 0;
}

int dial(const char *host, const char *port) {
  struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
  struct addrinfo *found;
  int err = getaddrinfo(host, port, &hints, &found);
  if (err != 0) {
    fprintf(stderr, "%s\n", gai_strerror(err));
    return -1;
  }
  int fd = -1;
  for (struct addrinfo *a = found; a != NULL; a = a->ai_next) {
    fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0)
      continue;
    if (connect(fd, a->ai_addr, a->ai_addrlen) == 0)
      break;
    close(fd);
    fd = -1;
  }
  freeaddrinfo(found);
  return fd;
}

int family(const char *host) {
  struct addrinfo *found = NULL, *a;
  if (getaddrinfo(host, NULL, NULL, &found))
    return -1;
  for (a = found; a; a = a->ai_next)
    if (a->ai_family == AF_INET)
      break;
  freeaddrinfo(found);
  return a ? a->ai_family : 0; // expected-error {{'a' points into what 'found' owned before it was released by 'freeaddrinfo' [weavec-safe:stale-borrow]}}
}

int kept(const char *host) {
  struct addrinfo *found = NULL;
  if (getaddrinfo(host, NULL, NULL, &found))
    return -1;
  return found->ai_family; // expected-error {{returning while 'found' may still own its block [weavec-safe:owner-leak]}}
}

int interfaces(void) {
  struct ifaddrs *all;
  if (getifaddrs(&all) == -1)
    return -1;
  int n = 0;
  for (struct ifaddrs *i = all; i; i = i->ifa_next)
    n += (i->ifa_flags & IFF_UP) != 0;
  freeifaddrs(all);
  return n;
}

int real(const char *path) {
  char *r = realpath(path, NULL);
  if (!r)
    return -1;
  puts(r);
  free(r);
  return 0;
}

int realHere(const char *path) {
  char there[PATH_MAX];
  char *r = realpath(path, there);
  return r ? puts(r) : -1;
}

int realLost(const char *path) {
  char *r = realpath(path, NULL);
  return r ? puts(r) : -1; // expected-error {{returning while 'r' may still own its block [weavec-safe:owner-leak]}}
}

int listed(const char *path) {
  struct dirent **all;
  int n = scandir(path, &all, NULL, alphasort);
  if (n < 0)
    return -1;
  for (int i = 0; i < n; i++) {
    puts(all[i]->d_name);
    free(all[i]);
  }
  free(all);
  return n;
}

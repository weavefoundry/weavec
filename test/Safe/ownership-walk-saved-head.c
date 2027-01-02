// RFC 0043 amendment 180: a list may be walked with the pointer that a call
// filled or returned, and given up by the one that kept its head.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <netdb.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>
#include <weavec.h>

struct node {
  int value;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
struct node *WEAVEC_OWNED make(void);
int fill(struct node *WEAVEC_OWNED_IF(return == 0) *out);
void drop(struct node *WEAVEC_OWNED n);
int use(int value);

int dial(const char *host) {
  struct addrinfo *res, *ressave;
  int fd = -1;
  if (getaddrinfo(host, "80", NULL, &res) != 0)
    return -1;
  ressave = res;
  do {
    fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0)
      continue;
    if (connect(fd, res->ai_addr, res->ai_addrlen) == 0)
      break;
    close(fd);
  } while ((res = res->ai_next) != NULL);
  freeaddrinfo(ressave);
  return res ? fd : -1;
}

int returned(void) {
  struct node *p = make(), *save = p;
  int all = 0;
  while (p) {
    all += use(p->value);
    p = p->next;
  }
  drop(save);
  return all;
}

int filled(void) {
  int all = 0;
  struct node *p, *save;
  for (int i = 0; i < 3; ++i) {
    if (fill(&p) != 0)
      continue;
    save = p;
    for (; p; p = p->next)
      all += use(p->value);
    drop(save);
  }
  return all;
}

int stale(const char *host) {
  struct addrinfo *p, *save;
  if (getaddrinfo(host, "80", NULL, &p) != 0)
    return 0;
  save = p;
  for (; p; p = p->ai_next)
    if (p->ai_family == AF_INET)
      break;
  freeaddrinfo(save);
  return p ? p->ai_family : 0; // expected-error {{'p' points into what 'save' owned before it was released by 'freeaddrinfo' [weavec-safe:stale-borrow]}}
}

int stale_node(void) {
  struct node *p = make(), *save = p;
  if (p)
    p = p->next;
  drop(save);
  return p ? p->value : 0; // expected-error {{'p' points into what 'save' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
}

void leaks(int x) {
  struct node *p = make(), *save = p;
  while (p)
    p = p->next;
  if (x)
    drop(save);
} // expected-error {{'save' goes out of scope while it may still own its block, when 'x' is 0 [weavec-safe:owner-leak]}}

// What a call filled points into the owner that it was stored in, as what a
// call returned does.
int add(struct list *l) {
  struct node *n = NULL;
  if (fill(&n) != 0 || !n)
    return -1;
  n->next = l->head;
  l->head = n;
  n->value = 1;
  return 0;
}

int add_and_drop(struct list *l) {
  struct node *n = NULL;
  if (fill(&n) != 0 || !n)
    return -1;
  n->next = l->head;
  l->head = n;
  drop(l->head);
  l->head = NULL;
  n->value = 1; // expected-error {{'n' points into what 'l->head' owned before it was moved to 'drop' [weavec-safe:stale-borrow]}}
  return 0;
}

// `free(x), *(&(x)) = NULL`: a slot by another name.
#define SAFE_FREE(x) (free(x), *(&(x)) = NULL)
struct named {
  char *WEAVEC_OWNED name;
};
static struct named names[4];
void clear(int i) { SAFE_FREE(names[i].name); }
void not_cleared(int i) { (free(names[i].name), names[i + 1].name = NULL); } // expected-error 1+ {{[weavec-safe:owner-}}

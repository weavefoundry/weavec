// RFC 0063: WEAVEC_OWNED_IF, a block that a function takes or leaves only with
// some results. All of this is correct, and accepted.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | count 0
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  char *WEAVEC_OWNED name;
  struct item *WEAVEC_OWNED next;
};
struct list {
  struct item *WEAVEC_OWNED head;
  int count;
};
enum status { LIST_OK, LIST_FULL };
void item_free(struct item *WEAVEC_OWNED it);

// Functions of other files.
int read_file(const char *WEAVEC_NULL_TERMINATED path,
              char *WEAVEC_OWNED_IF(return == 0) WEAVEC_NULL_TERMINATED_OR_NULL
                  *out);
enum status list_add(struct list *l,
                     struct item *WEAVEC_OWNED_IF(return == LIST_OK) it);
bool list_push(struct list *l, struct item *WEAVEC_OWNED_IF(return) it);
struct item *list_put(struct list *l WEAVEC_LIFETIMEBOUND,
                      struct item *WEAVEC_OWNED_IF(return != NULL) it);

int show_file(const char *WEAVEC_NULL_TERMINATED path) {
  char *text = NULL;
  if (read_file(path, &text) != 0)
    return -1;
  puts(text ? text : "");
  free(text);
  return 0;
}
int show_file_later(const char *WEAVEC_NULL_TERMINATED path) {
  char *text = NULL;
  const int rc = read_file(path, &text);
  if (rc < 0)
    return rc;
  if (rc == 0)
    puts(text ? text : "");
  free(text);
  return rc;
}
int add_new(struct list *l) {
  struct item *it = calloc(1, sizeof *it);
  if (!it)
    return -1;
  if (list_add(l, it) != LIST_OK) {
    item_free(it);
    return -1;
  }
  return 0;
}
// What the block owns is the caller's again too.
int add_named(struct list *l, const char *WEAVEC_NULL_TERMINATED name) {
  struct item *it = calloc(1, sizeof *it);
  if (!it)
    return -1;
  it->name = strdup(name);
  if (!it->name) {
    free(it);
    return -1;
  }
  const enum status s = list_add(l, it);
  if (s) {
    free(it->name);
    free(it);
    return -1;
  }
  return 0;
}
int add_empty(struct list *l) {
  struct item *it = calloc(1, sizeof *it);
  if (!it)
    return -1;
  if (!list_push(l, it)) {
    free(it);
    return -1;
  }
  return 0;
}
// A result that is a pointer, tested in each way.
int put_new(struct list *l) {
  struct item *it = calloc(1, sizeof *it);
  if (!it)
    return -1;
  struct item *there = list_put(l, it);
  if (!there) {
    item_free(it);
    return -1;
  }
  there->next = NULL;
  return 0;
}
int put_direct(struct list *l) {
  struct item *it = calloc(1, sizeof *it);
  if (!it)
    return -1;
  if (list_put(l, it) == NULL) {
    item_free(it);
    return -1;
  }
  return 0;
}

// Their bodies.
enum status list_add(struct list *l,
                     struct item *WEAVEC_OWNED_IF(return == LIST_OK) it) {
  if (l->count > 10)
    return LIST_FULL;
  it->next = l->head;
  l->head = it;
  l->count++;
  return LIST_OK;
}
bool list_push(struct list *l, struct item *WEAVEC_OWNED_IF(return) it) {
  return list_add(l, it) == LIST_OK;
}
int read_file(const char *WEAVEC_NULL_TERMINATED path,
              char *WEAVEC_OWNED_IF(return == 0) WEAVEC_NULL_TERMINATED_OR_NULL
                  *out) {
  int rc = -1;
  char *buf = NULL;
  FILE *f = fopen(path, "r");
  if (!f)
    return -1;
  buf = calloc(1, 100);
  if (!buf)
    goto done;
  if (fread(buf, 1, 99, f) == 0)
    goto done;
  *out = buf;
  buf = NULL;
  rc = 0;
done:
  free(buf);
  fclose(f);
  return rc;
}
int read_config(char *WEAVEC_OWNED_IF(return == 0)
                    WEAVEC_NULL_TERMINATED_OR_NULL *out) {
  return read_file("config", out);
}
// It may clear what it leaves nothing in.
bool make_name(int n, char *WEAVEC_OWNED_IF(return) *out) {
  *out = NULL;
  if (n < 0)
    return false;
  *out = malloc(8);
  return *out != NULL;
}
// With the condition, a null pointer needs nothing.
int keep(struct list *l, struct item *WEAVEC_OWNED_IF(return >= 0) it) {
  if (!it)
    return 0;
  if (l->head)
    return -1;
  l->head = it;
  return 1;
}

// Pointers to functions, `realloc` among them.
struct hooks {
  void *WEAVEC_OWNED (*grow)(void *WEAVEC_OWNED_IF(return != NULL), size_t);
  void (*release)(void *WEAVEC_OWNED);
  enum status (*add)(struct list *,
                     struct item *WEAVEC_OWNED_IF(return == LIST_OK));
};
static struct hooks hooks = {realloc, free, list_add};
struct out {
  char *WEAVEC_OWNED buffer;
  size_t length;
};
int ensure(struct out *o, size_t need) {
  char *bigger = NULL;
  if (need <= o->length)
    return 1;
  bigger = (char *)hooks.grow(o->buffer, need);
  if (bigger == NULL) {
    hooks.release(o->buffer);
    o->length = 0;
    o->buffer = NULL;
    return 0;
  }
  o->buffer = bigger;
  o->length = need;
  return 1;
}
int add_by_hook(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it) {
  if (hooks.add(l, it) != LIST_OK)
    return -1;
  return 0;
}

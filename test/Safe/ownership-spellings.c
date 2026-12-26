// RFC 0043 amendment 158: what a macro makes of a statement (parts of a comma,
// `&*p`, a `memset` of all of an object, `?:` around an argument) means what
// the plain statement does.
// RUN: %weavec_cc -std=gnu11 -fsyntax-only -fweavec-safe -Werror %s
#include <stddef.h>
#include <string.h>
#include <weavec.h>

struct mark {
  int line;
};
struct node {
  char *WEAVEC_OWNED tag;
};
struct event {
  struct mark mark;
  char *WEAVEC_OWNED tag;
};
int emit(struct event *WEAVEC_DROPS e);

// The parts of the comma before the move ran before it.
int dump(struct node *nodes, int index, struct mark mark) {
  struct event event;
  struct node *node = nodes + index;
  (memset(&event, 0, sizeof(event)), event.mark = mark, event.tag = node->tag);
  node->tag = NULL;
  return emit(&event);
}

// A `memset` of the slot assigns it.
struct queue {
  struct event *WEAVEC_OWNED start;
  int head;
};
int use(struct event *e);
int in_place(struct queue *q) {
  struct event *slot = &q->start[q->head];
  struct event now;
  now = *slot;
  memset(slot, 0, sizeof(*slot));
  int r = use(&now);
  *slot = now;
  return r;
}

// `&*d` is `d`.
#define CLEAR(object) memset(&(object), 0, sizeof(object))
struct document {
  char *WEAVEC_OWNED start;
  int n;
};
void document_init(struct document *d) { CLEAR(*d); }

// An argument that is a `void *` for the callback's own use.
typedef int read_handler(void *data, size_t size);
struct parser {
  char *WEAVEC_OWNED buffer;
  read_handler *handler;
  void *data;
  int own;
};
int fill(struct parser *p) {
  return p->handler(p->own ? (void *)p : p->data, 16);
}

// A call whose result nothing uses, or whose result cannot lead into the
// object, keeps no address of it.
struct token {
  int type;
  char *WEAVEC_OWNED value;
};
struct tokens {
  struct token *WEAVEC_OWNED start;
  int used, size;
  int *WEAVEC_OWNED indents;
  int top, indent;
};
static int pop(struct tokens *q) { return q->indents[--q->top]; }
static struct mark place(const struct token *t) {
  return (struct mark){t->type};
}
int unroll(struct tokens *q, int column) {
  struct token token;
  int lines = 0;
  while (q->indent > column) {
    (memset(&token, 0, sizeof(token)), token.type = 1);
    lines += place(&token).line;
    if (q->used == q->size)
      return 0;
    q->start[q->used++] = token;
    q->indent = pop(q);
  }
  return lines;
}

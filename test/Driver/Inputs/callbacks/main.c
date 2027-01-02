#include <stdlib.h>
#include <string.h>

typedef char *(*make_fn)(int n);

struct node {
  struct node *next;
  void *data;
};
struct list {
  struct node *head;
  void (*destroy)(void *data);
  void (*visit)(const void *data);
};

static char *make(int n) { return calloc((size_t)n + 1, 1); }
static const make_fn makers[] = {make};

struct list *list_new(void (*destroy)(void *data)) {
  struct list *l = calloc(1, sizeof *l);
  if (l == NULL)
    return NULL;
  l->destroy = destroy;
  return l;
}

int list_push(struct list *l, void *data) {
  struct node *n = calloc(1, sizeof *n);
  if (n == NULL)
    return -1;
  n->data = data;
  n->next = l->head;
  l->head = n;
  return 0;
}

void list_free(struct list *l) {
  struct node *n = l->head;
  while (n != NULL) {
    struct node *next = n->next;
    if (l->visit)
      l->visit(n->data);
    if (l->destroy)
      l->destroy(n->data);
    free(n);
    n = next;
  }
  free(l);
}

// It only reads: the block that is lost is its caller's to release.
void print(char *text) {
  if (text != NULL && text[0] != 0)
    exit(1);
}

int main(void) {
  struct list *l = list_new(free);
  if (l == NULL)
    return 1;
  list_push(l, strdup("a"));
  list_push(l, makers[0](3));
  print(make(3));
  list_free(l);
  return 0;
}

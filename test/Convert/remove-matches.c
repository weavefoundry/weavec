// Loops that take every node that matches out of a singly linked list, as a
// collector's sweep and a filter are written (RFC 0043, amendment 174).
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct object {
  int value;
  bool marked;
  char *name;
  struct object *next;
};
struct heap {
  struct object *objects;
  size_t count, bytes;
};
static struct heap heap;

static struct object *make(struct heap *h, int value) {
  struct object *o = malloc(sizeof *o);
  if (o == NULL)
    abort();
  char text[32];
  snprintf(text, sizeof text, "object %d", value);
  o->name = strdup(text);
  o->value = value;
  o->marked = false;
  o->next = h->objects;
  h->objects = o;
  h->count++;
  h->bytes += sizeof *o + strlen(text) + 1;
  return o;
}

static void object_free(struct object *o) {
  free(o->name);
  free(o);
}

// What the marks left.
static void sweep(void) {
  struct object *previous = NULL;
  struct object *object = heap.objects;
  while (object != NULL) {
    if (object->marked) {
      object->marked = false;
      previous = object;
      object = object->next;
    } else {
      struct object *unreached = object;
      object = object->next;
      if (previous != NULL) {
        previous->next = object;
      } else {
        heap.objects = object;
      }
      heap.count--;
      object_free(unreached);
    }
  }
}

static void remove_multiples(struct heap *h, int of) {
  struct object *prev = NULL, *cur = h->objects;
  while (cur) {
    struct object *next = cur->next;
    if (cur->value % of == 0) {
      if (prev)
        prev->next = next;
      else
        h->objects = next;
      h->count--;
      object_free(cur);
    } else {
      prev = cur;
    }
    cur = next;
  }
}

static int remove_named(struct heap *h, const char *part) {
  struct object *prev = NULL, *cur = h->objects;
  int removed = 0;
  while (cur) {
    if (strstr(cur->name, part) == NULL) {
      prev = cur;
      cur = cur->next;
      continue;
    }
    struct object *gone = cur;
    if (prev)
      prev->next = cur->next;
    else
      h->objects = cur->next;
    cur = cur->next;
    object_free(gone);
    h->count--;
    removed++;
  }
  return removed;
}

static void show(const char *what, const struct heap *h) {
  printf("%s (%zu):", what, h->count);
  for (const struct object *o = h->objects; o; o = o->next)
    printf(" %d", o->value);
  printf("\n");
}

int main(void) {
  for (int i = 1; i <= 24; i++)
    make(&heap, i)->marked = i % 4 != 0 && i != 23;
  show("made", &heap);
  sweep();
  show("swept", &heap);
  remove_multiples(&heap, 3);
  show("no multiples of 3", &heap);
  printf("%d removed\n", remove_named(&heap, "1"));
  show("no 1", &heap);
  remove_multiples(&heap, 1);
  show("none", &heap);
  sweep();
  make(&heap, 7);
  sweep();
  show("empty", &heap);
  return 0;
}

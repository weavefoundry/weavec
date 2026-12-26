// RFC 0061 §2 and §4: what `weavec fix` does not write, since the program
// could mean something else, and what is no error to begin with.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: %weavec fix %t/f.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/f.c
// RUN: not %weavec check %t/f.c -- | FileCheck %s --check-prefix=LEFT
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

// FIX: with a choice or a withdrawn fix

// A variable that is also given a literal is not an owner.
// FIXED: {{^}}static const char *scheme = "file://";
static const char *scheme = "file://";
void setScheme(const char *text) {
  // LEFT-DAG: 'strdup' returns an owner and 'scheme' is not one
  scheme = strdup(text);
}
const char *getScheme(void) { return scheme; }

// A text the caller lends is not taken.
struct entry { char *WEAVEC_OWNED name; };
// FIXED: {{^}}void rename_entry(struct entry *e, const char *{{(WEAVEC_ESCAPES )?}}name) {
void rename_entry(struct entry *e, const char *name) {
  free(e->name);
  // LEFT-DAG: 'e->name' is an owner and '(char *)name' is borrowed for this call
  e->name = (char *)name;
}

// An owner that goes to another one may be read as a reference to it: null
// would change the program, so the reader chooses.
struct node { struct node *WEAVEC_OWNED next; int value; };
struct stack { struct node *WEAVEC_OWNED top; };
static struct node *WEAVEC_OWNED spare;
void keep(struct stack *s) {
  // LEFT-DAG: 's->top' is left moved when 'keep' returns
  // LEFT-DAG: note: choice: write 's->top = NULL;' next, if nothing reads it as a reference after this
  // FIXED: {{^}}  free(spare);
  // FIXED-NEXT: {{^}}  spare = s->top;
  // FIXED-NEXT: {{^}}}
  free(spare);
  spare = s->top;
}

// What is stored has its owner there: the result refers to it.
struct table { struct node *WEAVEC_OWNED first; };
// FIXED: {{^}}struct node *add(struct table *t, int value) {
struct node *add(struct table *t, int value) {
  struct node *n = calloc(1, sizeof *n);
  if (n == NULL)
    abort();
  n->value = value;
  n->next = t->first;
  t->first = n;
  return n;
}

// `if (full) text = grow(text);` gives a new block in the next statement: it
// is no error that the first is gone in between.
static char *WEAVEC_OWNED text;
static size_t size;
static char *WEAVEC_OWNED grow(char *WEAVEC_OWNED old, size_t to) {
  char *made = realloc(old, to);
  if (made == NULL)
    abort();
  return made;
}
// LEFT-NOT: owner-slot
void reserve(size_t to) {
  if (to > size)
    text = grow(text, to);
}

// What a function only finds has its owner where it was found, whatever a
// caller does with it.
struct tree { struct node *WEAVEC_OWNED first; };
// FIXED: {{^}}static struct node *find(const struct tree *t, int value) {
static struct node *find(const struct tree *t, int value) {
  struct node *n = t->first;
  while (n && n->value != value)
    n = n->next;
  return n;
}
// FIXED: {{^}}struct node *find_or_first(const struct tree *t, int value) {
struct node *find_or_first(const struct tree *t, int value) {
  struct node *found = find(t, value);
  return found ? found : t->first;
}
void forget(struct tree *t, int value) {
  // LEFT-DAG: 'find_or_first(t, value)' is released by 'free' and is not an owner
  free(find_or_first(t, value));
}

// Nor is a text it was lent one of its caller's.
// FIXED: {{^}}static void *without_const(const char *{{.*}}) { return (void *)
static void *without_const(const char *text) { return (void *)text; }
void name_entry(struct entry *e, const char *name, int copy) {
  char *made = copy ? strdup(name) : NULL;
  if (!copy)
    // LEFT-DAG: 'made' is assigned over while it may still own its block
    made = without_const(name);
  free(e->name);
  e->name = made;
}

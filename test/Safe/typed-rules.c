// RFC 0042 §3: the rules typed memory adds to Safe C's, each with an
// accepted and a rejected form: counted-pair, string-write, string-index,
// field-address, and pointer-cast and pointer-bytes tightened.
// The rules below are those of -fweavec-safe-bounds=declared (RFC 0056 §9),
// where a pointer with no declared bound is one object.
// RUN: %weavec_cc -fsyntax-only -ferror-limit=0 -fweavec-safe-bounds=declared -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// (RFC 0041 amendment 48.)
// RUN: %weavec_cc -fno-builtin -fsyntax-only -ferror-limit=0 -fweavec-safe-bounds=declared -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdlib.h>
#include <string.h>

struct vec { int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data; size_t len, cap; };
struct node { struct node *next; int value; };
struct plain { long a, b; };
struct small { int x; };
struct big { int x, y, z; };
int use(int *p);
void edit(char *p);

// counted-pair
int grow(struct vec *v) {
  v->cap *= 2; // expected-error {{'cap' bounds 'data' and is assigned without it [weavec-safe:counted-pair]}}
  int *d = realloc(v->data, v->cap * sizeof *d);
  if (d == NULL)
    return -1;
  v->data = d;
  return 0;
}

int growPaired(struct vec *v) {
  size_t cap = v->cap ? 2 * v->cap : 8;
  int *d = realloc(v->data, cap * sizeof *d);
  if (d == NULL)
    return -1;
  v->data = d;
  v->cap = cap;
  return 0;
}

int growCountFirst(struct vec *v, size_t cap) {
  v->cap = cap; // expected-error {{'cap' and 'data' are assigned with a call between them [weavec-safe:counted-pair]}}
  v->data = calloc(cap, sizeof *v->data); // expected-error {{[weavec-safe:owner-leak]}}
  return v->data == NULL;
}

void steps(struct vec *v) {
  v->len++;
  v->cap--;  // a decrease alone
  v->cap += 1; // checked at run time
  v->cap = 0;
}

// A struct that starts as zero: its count is set once, after its pointer was
// tested or before it is allocated (each is checked at run time).
struct vec *WEAVEC_OWNED vecNew(size_t cap) {
  struct vec *v = malloc(sizeof *v);
  if (v == NULL)
    return NULL;
  v->len = 0;
  v->data = calloc(cap, sizeof *v->data);
  if (v->data == NULL) {
    free(v);
    return NULL;
  }
  v->cap = cap;
  return v;
}
struct vec vecMake(size_t cap) {
  struct vec v = {0};
  v.cap = cap;
  v.data = calloc(v.cap, sizeof *v.data);
  if (v.data == NULL)
    v.cap = 0;
  return v;
}
int vecAgain(struct vec *v, size_t cap) {
  free(v->data);
  v->data = calloc(cap, sizeof *v->data);
  if (v->data == NULL)
    return -1;
  v->cap = cap; // expected-error {{'cap' bounds 'data' and is assigned without it [weavec-safe:counted-pair]}}
  return 0;
}
struct vec vecTwice(size_t cap) {
  struct vec v = {0};
  v.data = calloc(cap, sizeof *v.data);
  if (v.data == NULL)
    return v;
  v.cap = cap;     // expected-error {{counted-pair}}
  v.len = 1;
  v.cap = 2 * cap; // expected-error {{counted-pair}}
  return v;
}
struct vec vecCopy(struct vec from, size_t cap) {
  struct vec v = from;
  if (v.data == NULL)
    v.data = calloc(cap, sizeof *v.data);
  v.len = 0;
  v.cap = cap; // expected-error {{counted-pair}}
  return v;
}

static int four[4];
struct vec fixed = {four, 0, 4};
struct vec over = {four, 0, 8}; // expected-error {{'data' is initialized with fewer bytes than 'cap' gives it [weavec-safe:counted-pair]}}

// string-write and string-index
void trim(char *WEAVEC_NULL_TERMINATED s) {
  s[strlen(s) - 1] = '\0'; // expected-error {{store through 's', which points into a string: safe code only reads a string [weavec-safe:string-write]}}
}

void trimCounted(char *WEAVEC_COUNTED_BY(cap) s, size_t cap) {
  size_t n = strnlen(s, cap);
  if (n > 0)
    s[n - 1] = '\0';
}

void pass(char *WEAVEC_NULL_TERMINATED s) {
  edit(s); // expected-error {{'s' points into a string, and 'p' of 'edit' may write through it: safe code only reads a string [weavec-safe:string-write]}}
}

// Who takes the block over may do with it what it likes.
struct named { char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name; };
void keep(void *WEAVEC_OWNED block);
void look(void *block);
void hand_over(struct named *n) {
  look(n->name); // expected-error {{'n->name' points into a string, and 'block' of 'look' may write through it: safe code only reads a string [weavec-safe:string-write]}}
  keep(n->name);
  n->name = NULL;
}
void name_free(struct named *n) {
  free(n->name);
  n->name = NULL;
}

size_t count(const char *WEAVEC_NULL_TERMINATED s) {
  size_t n = 0;
  for (; *s; s++)
    n++;
  return n;
}

char at(const char *WEAVEC_NULL_TERMINATED s, size_t i) {
  return s[i]; // expected-error {{'s' points into a string and is indexed or moved by a variable or backward; a string is read at its current byte and stepped forward by constants [weavec-safe:string-index]}}
}

char measured(const char *WEAVEC_NULL_TERMINATED s, size_t i) {
  size_t n = strlen(s);
  return i < n ? s[i] : 0;
}

char back(const char *WEAVEC_NULL_TERMINATED s) {
  const char *p = s;
  p++;
  p--; // expected-error {{[weavec-safe:string-index]}}
  return s[1];
}

// field-address (test/Safe/returned-link.c has what may be returned)
const struct node **link(struct node *n WEAVEC_LIFETIMEBOUND) {
  return (const struct node **)&n->next; // expected-error {{the address of a pointer field cannot leave a safe function [weavec-safe:field-address]}}
}

void unlink(struct node **head);
void unlinkFirst(struct node *list) {
  unlink(&list->next); // (amendment 27: the parameter declares the same)
}
void unlinkOwned(struct node *WEAVEC_OWNED *head);
void unlinkTaken(struct node *list) {
  unlinkOwned(&list->next); // expected-error {{[weavec-safe:field-address]}} expected-error {{what '&list->next' points to are references}}
}

int last(struct node *list) {
  struct node **at = &list->next; // stays in the function
  while (*at != NULL && (*at)->next != NULL)
    at = &(*at)->next;
  return *at != NULL ? (*at)->value : list->value;
}

// pointer-cast
long pun(struct node *n) {
  return ((struct plain *)n)->a; // expected-error {{converting 'struct node *' to 'struct plain *': 'struct node' holds a pointer [weavec-safe:pointer-cast]}}
}

// RFC 0054 §2.1: checked where they are made (a `struct small` is there;
// the object is plain).
int fromVoid(void *context) {
  struct small *s = context;
  return s->x;
}

void bytesFromVoid(void *context) {
  char *b = context;
  b[0] = 0;
}

int views(struct small *s, char *WEAVEC_SIZED_BY(n) bytes, size_t n) {
  const unsigned char *read = (const unsigned char *)s; // read-only bytes
  struct big *grown = (struct big *)s;   // its accesses are compared with s's object
  struct small *header = (struct small *)bytes; // bytes hide no pointer
  struct small *made = malloc(sizeof *made);    // an allocation's result
  int r = read[0] + grown->x + header->x + (made != NULL);
  free(made);
  return r;
}

// pointer-bytes: whole objects only
void clear(struct node *WEAVEC_COUNTED_BY(k) n, size_t k) {
  memset(n, 0, sizeof *n);
  memset(n, 0, k * sizeof *n);
  memset(n, 0, 4); // expected-error {{writing 'struct node' as bytes could forge the pointers it holds [weavec-safe:pointer-bytes]}}
}

// RFC 0050 §5.1 (D4): a C library call that may access more through a
// pointer to one object than the object has (it stopped when it ran).
void clearOne(struct node *n, size_t k) {
  memset(n, 0, sizeof *n);
  memset(n, 0, k * sizeof *n); // expected-error {{'n' points to one object, and 'memset' may access more than its 16 bytes through it [weavec-safe:call-args]}}
}
void copyFixed(char *to, const char *from) {
  memcpy(to, from, 1);
  memcpy(to, from, 2); // expected-error {{'to' points to one object, and 'memcpy' may access more than its 1 byte through it [weavec-safe:call-args]}} expected-error {{'from' points to one object, and 'memcpy' may access more than its 1 byte through it [weavec-safe:call-args]}}
}

// counted-pair: a pair under a case label, and in a nested struct.
struct desc { int *WEAVEC_COUNTED_BY(n) p; int n; };
struct outer { struct desc d; int arr[10]; };
void labeled(struct desc *d, struct vec *o, int k) {
  switch (k) {
  case 1:
    d->n = (int)o->cap;
    d->p = o->data;
    break;
  default:
    break;
  }
}
void nested(struct outer *o) {
  static int arr[10];
  o->d.p = arr;
  o->d.n = 10;
}

// call-args, for typed functions: a pointer to one object stored where a
// declaration bounds it, or returned as a bounded result; releasing a string
// is not a write.
struct cursor { const char *WEAVEC_NULL_TERMINATED next; };
void point(struct cursor *c, const char *WEAVEC_ESCAPES text) {
  c->next = text; // expected-error {{'text' points to one object, and field 'next' has a bound [weavec-safe:call-args]}}
}
const char *WEAVEC_NULL_TERMINATED name(const char *one WEAVEC_LIFETIMEBOUND) {
  return one; // expected-error {{'one' points to one object, and the result has a bound [weavec-safe:call-args]}}
}
void release(char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED owned) { free(owned); }

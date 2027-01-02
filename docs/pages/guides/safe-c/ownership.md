---
title: Ownership
description: Every heap block in Safe C has one owner. How to write constructors, destructors, setters, realloc and containers that the compiler accepts, with WEAVEC_OWNED.
lead: Every heap block has one owner, the pointer responsible for freeing it. Say which one it is, and the compiler finds leaks, double frees and uses after free before the program runs.
keywords: [WEAVEC_OWNED, WEAVEC_BORROWED, use after free, double free, memory leak]
---

## Owners and borrows

`WEAVEC_OWNED` marks an owner. What it means depends on where it is:

| On a         | It means                                                            |
| ------------ | ------------------------------------------------------------------- |
| Result       | The caller gets a block, and has to free it                         |
| Parameter    | The function takes the block from its caller, and frees or keeps it |
| Struct field | The struct is responsible for the block                             |

A local becomes an owner when it receives one, for example from `malloc`. Any other pointer _borrows_: it can be used while the owner still has the block. Pointer parameters without the annotation are borrows, so most functions need nothing.

Files, pipes, directories and the lists of `getaddrinfo` are owned in the same way: see [Files and other handles](#files-and-other-handles). A file descriptor is a number, and has no owner.

Here is a constructor and its destructor:

```c accepted
struct item {
  char *WEAVEC_OWNED name;
  int count;
};

void item_free(struct item *WEAVEC_OWNED item) {
  if (!item)
    return;
  free(item->name);
  free(item);
}

struct item *WEAVEC_OWNED
item_new(const char *WEAVEC_NULL_TERMINATED name) {
  struct item *item = calloc(1, sizeof *item);
  if (!item)
    return NULL;
  item->name = strdup(name);
  if (!item->name) {
    item_free(item);
    return NULL;
  }
  return item;
}
```

`WEAVEC_OWNED` says who frees the name. To pass it to functions that take a string, say that it is one, too: `char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL name`.

<!-- since 0.26.0 -->

Version %VERSION% does not take the result of `strdup` for such a field. There, use `malloc(strlen(name) + 1)` and `memcpy`.
<!-- /since -->

Forget `free(item->name)` and `item_free` does not compile. Neither does an early return in `item_new` that drops `item`:

```c rejected owner-leak
int item_check(const char *WEAVEC_NULL_TERMINATED name) {
  char *copy = strdup(name);
  if (!copy)
    return -1;
  if (copy[0] == '#')
    return 0;   // copy is lost here
  free(copy);
  return 1;
}
```

The compiler starts every local at zero, so `goto fail` works too: at the label, each owner is null or holds its block, and freeing null does nothing.

### A flag that says who owns

<!-- since 0.26.0 -->

Version %VERSION% does not follow a flag. Copy the block, so that one local always owns it.

<!-- /since -->

A block that is owned on some paths only needs a flag, or a test that is made again where it is freed. The compiler follows the paths apart:

```c accepted
int shout(const char *text) {
  char small[64];
  char *buffer = small;
  bool heap = false;
  size_t size = strlen(text) + 1;
  if (size > sizeof small) {
    buffer = malloc(size);
    if (!buffer)
      return -1;
    heap = true;
  }
  memcpy(buffer, text, size);
  puts(buffer);
  if (heap)
    free(buffer);
  return 0;
}
```

The flag is a local variable whose address is not taken. A test of a member, such as `if (n == list->head)`, says the same when it is made again, until something changes a member of that name or a function is called that may.

## Replace what a field owns

Make the new value first. If that fails, the struct is as it was. Then free the old one:

```c accepted
struct item { char *WEAVEC_OWNED name; int count; };

int item_rename(struct item *item,
                const char *WEAVEC_NULL_TERMINATED name) {
  char *copy = strdup(name);
  if (!copy)
    return -1;
  free(item->name);
  item->name = copy;
  return 0;
}
```

Assigning over an owner that may still hold a block is `owner-leak`.

## Grow a block with realloc

`realloc` takes the old block only when it succeeds. Keep the result in a new local, test it, then store it:

```c accepted
struct bytes {
  unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) data;
  size_t capacity;
};

int bytes_grow(struct bytes *b) {
  size_t capacity = b->capacity ? 2 * b->capacity : 64;
  unsigned char *data = realloc(b->data, capacity);
  if (!data)
    return -1;   // b->data still owns the old block
  b->data = data;
  b->capacity = capacity;
  return 0;
}
```

`p = realloc(p, size)` is rejected, because it leaks the block when it fails, unless the next statement ends the program then (`if (!p) abort();`).

A pointer into the old block is no good after it has grown:

```c rejected stale-borrow
struct bytes {
  unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) data;
  size_t capacity;
};
int bytes_grow(struct bytes *b);

int first_after(struct bytes *b) {
  unsigned char *first = b->data;
  if (bytes_grow(b))
    return -1;
  return *first;   // the block may have moved
}
```

Take the pointer again after the call, or keep an index.

## Containers of owners

An array can own its elements as well as itself. Each `*` has its own annotation:

```c accepted
struct item { char *WEAVEC_OWNED name; int count; };
void item_free(struct item *WEAVEC_OWNED item);

struct items {
  struct item *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) data;
  size_t length, capacity;
};

struct item *WEAVEC_OWNED items_pop(struct items *v) {
  if (v->length == 0)
    return NULL;
  return v->data[--v->length];
}

void items_clear(struct items *v) {
  while (v->length > 0)
    item_free(items_pop(v));
  free(v->data);
  v->data = NULL;
  v->capacity = 0;
}
```

**The count says what the array holds.** Where a function takes an element out and lowers the count, as `items_pop` does, the compiler clears the element for you. So `free(a[i]); a[i] = a[--n];`, a loop that moves the later elements up, and one that keeps only some of them (`a[kept++] = a[i];`) compile as they are written. The last element may fill the gap only when it is not the one that leaves: `if (i < l->n) l->a[i] = last;`. See [`owner-slot`](/reference/rules/owner-slot/).

A local that you load from a field or an element only borrows. **To take the block out** of any other place, set the place to null, or to what comes next. The local owns the block from then on. You can also free it first, and clear its place in the next statement. A local that frees or gives away what it took is an owner, and you never have to say so. That way, no two places ever own the same block. Several blocks can be freed together before their places are set to null: `free(e->key); free(e->value); e->key = NULL; e->value = NULL;`.

An array of structs works the same way. Free what each struct owns, then the array:

```c accepted
struct item { char *WEAVEC_OWNED name; int count; };
struct inventory {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) items;
  size_t length, capacity;
};

void inventory_free(struct inventory *WEAVEC_DROPS v) {
  for (size_t i = 0; i < v->length; i++)
    free(v->items[i].name);
  free(v->items);
  v->items = NULL;
  v->length = v->capacity = 0;
}
```

A destructor that takes the address of the pointer says it there. After the call the pointer is null:

```c accepted
struct number { char *WEAVEC_OWNED digits; };
struct account { struct number *WEAVEC_OWNED balance; };

void number_free(struct number *WEAVEC_OWNED *WEAVEC_DROPS n) {
  if (*n != NULL)
    free((*n)->digits);
  free(*n);
  *n = NULL;
}

void account_free(struct account *WEAVEC_OWNED a) {
  if (a == NULL)
    return;
  number_free(&a->balance);
  free(a);
}
```

<!-- since 0.26.0 -->

Version %VERSION% does not have `WEAVEC_DROPS` on a pointer to an owner.

<!-- /since -->

A linked list owns each next node, and you edit it through a pointer to the link:

```c accepted
struct node { struct node *WEAVEC_OWNED next; int value; };

void list_remove(struct node *WEAVEC_OWNED *head, int value) {
  struct node *WEAVEC_OWNED *link = head;
  while (*link) {
    if ((*link)->value == value) {
      struct node *found = *link;
      *link = found->next;
      found->next = NULL;
      free(found);
      return;
    }
    link = &(*link)->next;
  }
}
```

Call it with the address of an owner: `list_remove(&list->head, 3)`. The owner may hold a block before the call and after it. The function answers for what it finds there: it cannot store over a block that it has not freed or moved.

The same edit with the node before it, `prev`, works too. A local that is loaded from a field, like `cur`, only borrows until the place that held it is assigned. From then on the block is the local's, with no annotation:

```c accepted
struct node { struct node *WEAVEC_OWNED next; int value; };
struct list { struct node *WEAVEC_OWNED head; };

void list_drop(struct list *l, int value) {
  struct node *prev = NULL, *cur = l->head;
  while (cur && cur->value != value) {
    prev = cur;
    cur = cur->next;
  }
  if (!cur)
    return;
  if (prev)
    prev->next = cur->next;
  else
    l->head = cur->next;
  free(cur);   // cur owns the block now, whichever place gave it up
}
```

An array of owners works the same way. The comparison says which element holds the block, so the function can empty that element and free the node by the pointer it was given:

```c accepted
struct node { int value; };
struct bag {
  struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap;
  size_t count;
};

void bag_remove(struct bag *b, struct node *n) {
  for (size_t i = 0; i < b->count; i++)
    if (b->items[i] == n) {
      b->items[i] = b->items[--b->count];   // the last one fills the gap
      free(n);
      return;
    }
}
```

To keep the order, close the gap with `memmove(&b->items[i], &b->items[i + 1], (b->count - i - 1) * sizeof *b->items)` and count one less.

A local array whose elements the function frees owns them, also with no annotation:

```c accepted
int longest(const char *WEAVEC_NULL_TERMINATED const *WEAVEC_COUNTED_BY(n) words, int n) {
  char **copies = malloc((size_t)n * sizeof *copies);
  int best = 0, made = 0;
  if (!copies)
    return -1;
  for (int i = 0; i < n; i++) {
    char *copy = strdup(words[i]);
    if (!copy)
      break;
    copies[made++] = copy;
  }
  for (int i = 0; i < made; i++)
    if ((int)strlen(copies[i]) > best)
      best = (int)strlen(copies[i]);
  for (int i = 0; i < made; i++)
    free(copies[i]);
  free(copies);
  return best;
}
```

<!-- since 0.26.0 -->

In version %VERSION%, a local that takes a block out of a field must be declared `WEAVEC_OWNED`, the field is cleared in the next statement, so is an element that leaves an array (`a[n] = NULL;` after `x = a[--n];`), a node in the middle of a list is taken out through a pointer to the link, and a function that removes an element from an array finds it by its index.
<!-- /since -->

### Values with a release function

A container of any kind of value holds `void *`, and the function that releases one. Write `WEAVEC_OWNED` on both. The function may be null, for values that need no release:

```c accepted
struct slot {
  char *WEAVEC_OWNED name;
  void *WEAVEC_OWNED value;
  struct slot *WEAVEC_OWNED next;
};
struct bag {
  struct slot *WEAVEC_OWNED first;
  void (*drop)(void *WEAVEC_OWNED value);
};
void bag_free(struct bag *WEAVEC_OWNED b) {
  while (b->first) {
    struct slot *s = b->first;
    b->first = s->next;
    if (b->drop)
      b->drop(s->value);
    free(s->name);
    free(s);
  }
  free(b);
}
```

The test is what says so. A block that is given to a container with no release function stays allocated, which [the leak check](/reference/runtime/#weavec_rt_leaks) finds.

<!-- since 0.26.0 -->

Version %VERSION% does not accept this: it takes the block for lost where the function is null. Give each container a release function there.
<!-- /since -->

### Rings

In a ring, `last->next = first` makes every node own the next one, and nothing owns the ring. So let the list own its first node, end at null as any list does, and go around by a function:

```c accepted
struct vertex { struct vertex *prev; struct vertex *WEAVEC_OWNED next; int id; };
struct ring { struct vertex *WEAVEC_OWNED first; struct vertex *last; };

struct vertex *after(const struct ring *r, const struct vertex *v) {
  return v->next ? v->next : r->first;
}

// Takes v out, and returns what comes after it: null if it was the only one.
struct vertex *cut(struct ring *r, struct vertex *v) {
  struct vertex *next = v->next;
  if (next)
    next->prev = v->prev;
  else
    r->last = v->prev;
  if (v->prev)
    v->prev->next = next;
  else
    r->first = next;
  free(v);
  return next ? next : r->first;
}

void ring_clear(struct ring *r) {
  while (r->first)
    cut(r, r->first);
}
```

`cut` reads `r->first` after the change. What `after(r, v)` returned before it would be `v` itself in a ring of one, and the compiler rejects a use of it.

If the number of nodes is known, an array whose elements hold the indexes of their neighbors is as good, and needs no `free` for each.

### Find and replace

A function that finds an entry returns a pointer into the structure. `WEAVEC_LIFETIMEBOUND` says which parameter it points into. The caller can then change what the entry owns, as if it had walked there itself:

```c accepted
struct entry {
  struct entry *WEAVEC_OWNED next;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL key;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL value;
};
struct map { struct entry *WEAVEC_OWNED buckets[64]; };
size_t hash(const char *WEAVEC_NULL_TERMINATED key);

struct entry *map_find(struct map *m WEAVEC_LIFETIMEBOUND,
                       const char *WEAVEC_NULL_TERMINATED key) {
  for (struct entry *e = m->buckets[hash(key) % 64]; e; e = e->next)
    if (e->key && strcmp(e->key, key) == 0)
      return e;
  return NULL;
}

int map_set(struct map *m, const char *WEAVEC_NULL_TERMINATED key,
            const char *WEAVEC_NULL_TERMINATED value) {
  char *copy = strdup(value);
  if (!copy)
    return -1;
  struct entry *e = map_find(m, key);
  if (e) {
    free(e->value);
    e->value = copy;
    return 0;
  }
  struct entry *added = calloc(1, sizeof *added);
  if (added)
    added->key = strdup(key);
  if (!added || !added->key) {
    free(copy);
    free(added);
    return -1;
  }
  size_t slot = hash(key) % 64;
  added->value = copy;
  added->next = m->buckets[slot];   // moves the old head into the new entry
  m->buckets[slot] = added;
  return 0;
}
```

<!-- since 0.26.0 -->

In version %VERSION%, the caller cannot change what the entry owns, which is [owner-path](/reference/rules/owner-path/). There, the function that replaces a value does its own search.
<!-- /since -->

With the mark, the compiler knows that a change of the map ends the entry, and rejects a use of `e` after it. Without it, the caller can still change the entry, but such a use is found only when the program runs. See [What a call may free](#what-a-call-may-free).

## Pointers a function keeps

A function may use a parameter while it runs. If it stores it somewhere that lasts longer, say so with `WEAVEC_ESCAPES`. If it returns it, or a pointer to something it owns, use `WEAVEC_LIFETIMEBOUND`, unless the function is only declared in this file, where the compiler sees that by itself:

```c accepted
struct node { struct node *next; int value; };
struct queue { struct node *last; };

void remember(struct queue *q, struct node *WEAVEC_ESCAPES n) {
  q->last = n;
}

struct node *second(struct node *n WEAVEC_LIFETIMEBOUND) {
  return n->next ? n->next : n;
}
```

A safe caller may pass the address of a local: the compiler puts the local on the heap. A caller that is not safe is trusted to keep the object for as long as the pointer is used.

A function that takes a block and stores it below another argument can say both. The caller can then go on using the block, until something changes what it was added to:

```c accepted
#include <stdlib.h>

struct item { int type; struct item *WEAVEC_OWNED next; };

void append(struct item *list, struct item *WEAVEC_OWNED WEAVEC_ESCAPES n);

struct item *add(struct item *list WEAVEC_LIFETIMEBOUND, int type) {
  struct item *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  append(list, n);
  n->type = type;
  return n;
}
```

The file that defines `append` is checked for it: the block must be below another parameter on every path, whatever the function returns. In one file, the compiler sees this without the annotation.

<!-- since 0.26.0 -->

Version %VERSION% does not accept this for a block that is stored in the one that the function returns, as in the next example.
<!-- /since -->

The same two words are for a function that builds a node out of others and returns it. The caller can go on using them, unless the result is null, and so tests that first:

```c accepted
struct expr {
  int op;
  struct expr *WEAVEC_OWNED left, *WEAVEC_OWNED right;
  struct expr *parent;
};

struct expr *WEAVEC_OWNED binary(int op,
                                 struct expr *WEAVEC_OWNED WEAVEC_ESCAPES left,
                                 struct expr *WEAVEC_OWNED WEAVEC_ESCAPES right);

struct expr *WEAVEC_OWNED sum(struct expr *WEAVEC_OWNED left,
                              struct expr *WEAVEC_OWNED right) {
  struct expr *e = binary('+', left, right);
  if (!e)
    return NULL;
  left->parent = e;
  right->parent = e;
  return e;
}
```

A struct that lives on the stack and holds a borrowed pointer, such as a cursor over some text, marks the field `WEAVEC_BORROWED`:

```c accepted
struct cursor {
  const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) text;
  size_t length, offset;
};

int next(struct cursor *c) {
  return c->offset < c->length ? c->text[c->offset++] : -1;
}

int first(const char *WEAVEC_COUNTED_BY(length) text, size_t length) {
  struct cursor c = {text, length, 0};
  return next(&c);
}
```

A function that fills in such a struct for its caller keeps what it is given in it. Say so with `WEAVEC_KEPT_BY`, which names the parameter that points to the struct:

```c accepted
struct lexer { const char *WEAVEC_BORROWED at; int line; };

void lexer_init(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) source) {
  lx->at = source;
  lx->line = 1;
}

int first_char(const char *source) {
  struct lexer lx;
  lexer_init(&lx, source);
  return *lx.at;
}
```

`first_char` may pass a pointer that it only borrows, because `lx` ends before the text does. If the text is freed first, the next use of `lx.at` is an error. `WEAVEC_ESCAPES` would allow `lexer_init` to keep the text anywhere, and then each caller would have to be allowed that too. `weavec fix` writes `WEAVEC_KEPT_BY`, and a function that only its own file declares needs nothing.

A function that sets several pointers of its caller names each of them. The caller's pointers are then borrows of the line:

```c accepted
bool split(const char *WEAVEC_KEPT_BY(key) WEAVEC_KEPT_BY(value) line,
           const char *WEAVEC_BORROWED *key,
           const char *WEAVEC_BORROWED *value) {
  const char *equals = strchr(line, '=');
  if (equals == NULL)
    return false;
  *key = line;
  *value = equals + 1;
  return true;
}
```

It goes on a struct that is given by value too, before its name, if the function copies the struct whole:

```c accepted
struct source {
  size_t (*read)(void *user, unsigned char *buffer, size_t size);
  void *WEAVEC_BORROWED user;
};
struct decoder { struct source from; size_t total; };

void decoder_init(struct decoder *d, struct source WEAVEC_KEPT_BY(d) from) {
  d->from = from;
  d->total = 0;
}
```

<!-- since 0.26.0 -->

Version %VERSION% does not have `WEAVEC_KEPT_BY`. There, a function returns the struct by value.
<!-- /since -->

Such a struct can be copied, passed to other functions, and returned. What it returns points into a parameter, so a function that a header declares marks that parameter `WEAVEC_LIFETIMEBOUND`, as if it returned the pointer:

```c accepted
struct part {
  const char *WEAVEC_BORROWED text;
  size_t length;
};

struct part first_word(const char *WEAVEC_NULL_TERMINATED line WEAVEC_LIFETIMEBOUND) {
  const char *end = strchr(line, ' ');
  return (struct part){line, end ? (size_t)(end - line) : strlen(line)};
}
```

Using the struct after its text was freed is an error, as it is for a pointer. The struct cannot be stored in memory that outlives the call, so a lexer that keeps its tokens gives them an offset and a length in place of a pointer.

An object on the heap may hold a borrowed pointer too. The function that makes it says so in the same way, and its result is then both an owner and a borrow:

```c accepted
struct lexer { const char *WEAVEC_BORROWED at; int line; };

struct lexer *WEAVEC_OWNED lexer_new(const char *source WEAVEC_LIFETIMEBOUND) {
  struct lexer *lx = malloc(sizeof *lx);
  if (lx == NULL)
    return NULL;
  lx->at = source;
  lx->line = 1;
  return lx;
}
void lexer_free(struct lexer *WEAVEC_OWNED lx) { free(lx); }

int first(const char *source) {
  struct lexer *lx = lexer_new(source);
  int c = lx != NULL ? *lx->at : 0;
  lexer_free(lx);
  return c;
}
```

Free the lexer before the text. The other order is [`stale-borrow`](/reference/rules/stale-borrow/), because `lexer_free` may read the text. Storing the lexer in a caller's object, or returning one that refers to a local, is [`escape`](/reference/rules/escape/).

<!-- since 0.26.0 -->

Version %VERSION% does not accept `lexer_new`. There, `source` is `WEAVEC_ESCAPES`, and so is each caller's pointer.
<!-- /since -->

A container of borrowed pointers owns its array and none of what the pointers point to. `WEAVEC_BORROWED` after the inner `*` says that:

```c accepted
struct words {
  const char *WEAVEC_BORROWED *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) at;
  size_t count;
};

/* Where each word of the text begins. */
struct words words_of(const char *WEAVEC_NULL_TERMINATED text WEAVEC_LIFETIMEBOUND) {
  struct words w = {0};
  const char **at = calloc(strlen(text) + 1, sizeof *at);
  if (at == NULL)
    return w;
  size_t count = 0;
  for (size_t i = 0; text[i] != '\0'; i++)
    if (text[i] != ' ' && (i == 0 || text[i - 1] == ' '))
      at[count++] = text + i;
  w.at = at;
  w.count = count;
  return w;
}
```

The caller frees `w.at`, before or after the text, and uses no word once the text is gone.

A parameter can say it too. `void skip(const char *WEAVEC_BORROWED *at)` moves its caller's pointer and keeps no copy of it. A function in a header has to say so before a caller may give it the address of a borrowed pointer. See [pointers to pointers](/reference/rules/escape/#pointers-to-pointers).

<!-- since 0.26.0 -->

Version %VERSION% does not have `WEAVEC_BORROWED` on the pointers that a pointer points to.
<!-- /since -->

A function that keeps a parameter can be given to a function pointer whose type says the same: `void (*init)(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) source)`, or `WEAVEC_ESCAPES`. A type also says that a result points into a parameter: `char *(*skip)(char *p WEAVEC_LIFETIMEBOUND)`. Otherwise the caller could pass a local that is gone when the pointer is used.

## Functions that can fail

<!-- since 0.26.0 -->

Version %VERSION% does not have `WEAVEC_OWNED_IF`. A function there takes the block whatever it returns, and frees it when it fails.

<!-- /since -->

Many functions take a block, or fill in a pointer, only if they succeed. Say with which results they do so with `WEAVEC_OWNED_IF`:

```c accepted
struct item { char *WEAVEC_OWNED name; struct item *WEAVEC_OWNED next; };
struct list { struct item *WEAVEC_OWNED head; int count; };
void item_free(struct item *WEAVEC_OWNED it);

int list_add(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it);
int read_all(FILE *f, char *WEAVEC_OWNED_IF(return == 0) *out);

int add_or_free(struct list *l, struct item *WEAVEC_OWNED it) {
  if (list_add(l, it) != 0) {
    item_free(it); // the list did not take it
    return -1;
  }
  return 0;
}

int copy(FILE *from, FILE *to) {
  char *text = NULL;
  if (read_all(from, &text) != 0)
    return -1; // nothing to free
  if (text)
    fputc(text[0], to);
  free(text);
  return 0;
}
```

- The condition compares the function's result, `return`, with zero: `return == 0`, `return >= 0`, `return != NULL`, or only `return` or `!return`. An enumerator that is zero, such as `LIST_OK`, works too.
- On a parameter, the function takes the block with those results and leaves it alone with the others. Behind a parameter's first `*`, as in `*out`, the function leaves a block there with those results and nothing with the others.
- For a function that fills in a struct, put it before the `*`: `int parser_init(struct parser WEAVEC_OWNED_IF(return != 0) *p)`. When it fails, it leaves nothing in the struct, so `if (!parser_init(&p)) return 1;` is complete.
- For a struct that is passed by value, put it before the name: `bool items_push(struct items *v, struct item WEAVEC_OWNED_IF(return) it)`. When it fails, the caller still has what `it` owns: `if (!items_push(&v, it)) free(it.name);`.
- The caller tests the result before it uses, frees or forgets the block. The function's own body is checked as well, at each `return`.
- A `static` function needs none of this. The compiler reads it from the body.
- The same pointer can be filled again after you freed what it had, as in `while (next_item(it, &item) == 0) { use(item); item_free(item); }`. The compiler sets it to null before each call.
- `realloc` in a table of functions is `void *WEAVEC_OWNED (*grow)(void *WEAVEC_OWNED_IF(return != NULL), size_t)`.

`weavec fix` writes the condition for a parameter, a struct it points to, or a struct passed by value, when the body shows it.

## Blocks with several owners

<!-- since 0.26.0 -->

Version %VERSION% does not check reference counts.

<!-- /since -->

An interpreter's strings or a cache's buffers have many owners, and a count says how many. Mark the count with `WEAVEC_REFCOUNT`, and write the rest as you always have:

```c accepted
struct obj {
  int WEAVEC_REFCOUNT refs;
  char *WEAVEC_OWNED name;
};
struct list { struct obj *WEAVEC_OWNED items[16]; int n; };

struct obj *WEAVEC_OWNED obj_ref(struct obj *o) {
  o->refs++;
  return o;
}

void obj_unref(struct obj *WEAVEC_OWNED o) {
  if (--o->refs == 0) {
    free(o->name);
    free(o);
  }
}

int list_add(struct list *l, struct obj *o) {
  if (l->n == 16)
    return -1;
  l->items[l->n++] = obj_ref(o);
  return 0;
}
```

- Each `WEAVEC_OWNED` pointer to such a struct is one _share_ of the block. It is moved, given up or leaked like any owner, so a missing `obj_unref` and a use after it are errors when the program compiles.
- `o->refs++` counts a share, and the next owner that is given `o` takes it. A share that nobody takes is an error ([`owner-count`](/reference/rules/owner-count/)), and so is an owner that is given `o` without one.
- After `--o->refs`, `o` owns the whole block if the count is zero, and is gone if it is not. Test which.
- Atomic counts work too, with `atomic_fetch_add` and `atomic_fetch_sub`, and so do macros such as `Py_INCREF(o)`.
- An object that is never released, such as an interpreter's `null`, has a count that no count reaches, `(size_t)-1`. Test for it before each step: `if (o->refs != IMMORTAL && --o->refs == 0) free(o);`. It may be a `static` object.
- A plain pointer to a counted struct is a [reference](#pointers-that-only-refer), what others call a weak pointer. A child's `parent` is one: two owners that own each other are never freed, as in Rust and C++.

A function that gives a share up and says whether it was the last one has a [condition](#functions-that-can-fail) on its parameter. The count may be a struct of its own, inside each object:

```c accepted
struct ref { int WEAVEC_REFCOUNT count; };
struct conn { int fd; struct ref ref; char *WEAVEC_OWNED name; };

static bool ref_put(struct ref *WEAVEC_OWNED_IF(!return) r) {
  return --r->count == 0;
}

void conn_put(struct conn *WEAVEC_OWNED c) {
  if (ref_put(&c->ref)) {
    free(c->name);
    free(c);
  }
}
```

`weavec fix` recognizes a count by the test that leads to a release. It marks the count and the owners for you.

## Pointers that only refer

A pointer field marked neither `WEAVEC_OWNED` nor `WEAVEC_BORROWED` is a _reference_: a parent pointer, a cache entry, the last element of a list. You can store one whenever you like. The rules do not follow it, so the runtime does.

A block that a reference points to is not reused while the reference is there. If the block is freed anyway and something reads it through the reference, a checked build stops with `heap-use-after-free`. A [fast build](/guides/builds/) reads a block of zeros, and never another object.

<!-- since 0.26.0 -->

In version %VERSION%, loading the stale reference stops the program in both builds, unless the fast build has already reused the block.
<!-- /since -->

If a block is freed after a reference to it was stored, it cannot be reused at once. It waits for a [sweep](/reference/runtime/#when-a-sweep-runs), a search of memory for pointers to it. In a structure made of raw pointers between nodes, that has a cost. `weavec audit` lists each reference, and how many places in the code store into it. An owner or an index in its place avoids it.

You may change what an object owns through a reference, so a queue can keep a `tail`:

<!-- since 0.26.0 -->

Version %VERSION% wants a test of `q->head`, or a change through the owner, in most of what follows on lists.

<!-- /since -->

```c accepted
struct job { struct job *WEAVEC_OWNED next; int id; };
struct queue {
  struct job *WEAVEC_OWNED head;
  struct job *tail;   // the last job in the list
};

int queue_push(struct queue *q, int id) {
  struct job *job = calloc(1, sizeof *job);
  if (!job)
    return -1;
  job->id = id;
  if (q->head)
    q->tail->next = job;
  else
    q->head = job;
  q->tail = job;
  return 0;
}

struct job *WEAVEC_OWNED queue_pop(struct queue *q) {
  struct job *job = q->head;
  if (!job)
    return NULL;
  q->head = job->next;
  job->next = NULL;
  return job;
}
```

You may test `q->tail` or a count in place of `q->head`. That one says something about the other is known only to your program, so the compiler adds a test: storing the first job stops with [`owner-leak`](/reference/reports/#owner-leak) if `head` already owns one.

A queue may also keep the address of its last link, as `sys/queue.h` does. Declare it for what it points to, an owner: `struct job *WEAVEC_OWNED *tail`. Then `q->tail = &q->head` starts an empty queue, and `*q->tail = job; q->tail = &job->next;` appends. When you take out the last job, point `tail` at `head` again.

A function may take a node and link it in. The caller can go on using the node, which is now a borrow from the list:

```c accepted
struct node { struct node *WEAVEC_OWNED next; int value; };
struct list { struct node *WEAVEC_OWNED head; };

static void push(struct list *l, struct node *WEAVEC_OWNED n) {
  n->next = l->head;
  l->head = n;
}

int list_add(struct list *l, int value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  push(l, n);
  n->value = value;
  return 0;
}
```

- `push` needs no test of `n->next`. The compiler adds one, and the program stops with [`owner-leak`](/reference/reports/#owner-leak) if the node came with others behind it. This goes for every link from one node to another of its kind, as in `last->next = n;`.
- The caller's `n` is usable because the body of `push` is in the same file and shows where the node went. If `push` is in another file, use the node before you hand it over, or have `push` return it.
- If `push` can fail and release the node, test its result first: `if (push(l, n) < 0) return -1;`.

### Lists linked both ways

`next` owns the node after it, and `prev` and `tail` are plain pointers. A node leaves the list in constant time, as in any C program:

```c accepted
struct node { struct node *WEAVEC_OWNED next; struct node *prev; int key; };
struct list { struct node *WEAVEC_OWNED head; struct node *tail; };

void list_remove(struct list *l, struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  free(n);
}
```

- That `n->prev->next` is `n` is something that only the program knows. So the compiler adds the test, and the program stops with [`owner-leak`](/reference/reports/#owner-leak) if `n` is not in this list, or its links are wrong.
- After that assignment `n` owns its block. Free it, store it somewhere else, or return it as `struct node *WEAVEC_OWNED`. The compiler tells you if you forget.
- The last node leaves in the same way: `n = l->tail; l->tail = n->prev; if (l->tail) l->tail->next = NULL; else l->head = NULL; free(n);`.
- To move a node to the front, as an LRU cache does, take it out and then prepend it in the same way as above.
- Another node goes in front of `at` in the same way: `n->next = at; n->prev = at->prev; if (at->prev) at->prev->next = n; else l->head = n; at->prev = n;`. The compiler adds the test that the place really had `at`.
- A `static void detach(struct list *l, struct node *n)` may take the node out and do nothing more. The node is then its caller's, to free or to attach again. If other files call the function, let it return the node as `struct node *WEAVEC_OWNED`.

The links may be in a struct of their own (`n->link.next`), and a node may leave while you walk the list:

```c accepted
struct task { int id, wait; struct { struct task *WEAVEC_OWNED next; struct task *prev; } link; };
struct tasks { struct task *WEAVEC_OWNED first; };

void tick(struct tasks *s) {
  struct task *t, *next;
  for (t = s->first; t; t = next) {
    next = t->link.next;
    if (--t->wait > 0)
      continue;
    if (next)
      next->link.prev = t->link.prev;
    if (t->link.prev)
      t->link.prev->link.next = next;
    else
      s->first = next;
    free(t);
  }
}
```

### A container by macro

A macro can make one stack, queue or table for each type. Give it the function that releases an element, and name an owning pointer with a `typedef`, which carries `WEAVEC_OWNED` into the macro:

```c accepted
#include <stdlib.h>
#include <weavec.h>

#define DECLARE_STACK(name, T, drop)                                 \
  struct name {                                                      \
    T *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) items;               \
    size_t count, capacity;                                          \
  };                                                                 \
  static int name##_push(struct name *s, T item) {                   \
    if (s->count == s->capacity) {                                   \
      size_t capacity = s->capacity ? 2 * s->capacity : 8;           \
      T *items = realloc(s->items, capacity * sizeof *items);        \
      if (!items) {                                                  \
        drop(item);                                                  \
        return 0;                                                    \
      }                                                              \
      s->items = items;                                              \
      s->capacity = capacity;                                        \
    }                                                                \
    s->items[s->count++] = item;                                     \
    return 1;                                                        \
  }                                                                  \
  static void name##_free(struct name *s) {                          \
    for (size_t i = 0; i < s->count; i++)                            \
      drop(s->items[i]);                                             \
    free(s->items);                                                  \
    *s = (struct name){0};                                           \
  }

typedef char *WEAVEC_OWNED text;
static void nothing(int n) { (void)n; }

DECLARE_STACK(texts, text, free)
DECLARE_STACK(numbers, int, nothing)
```

`texts_push` takes the block it is given, and `numbers_push` copies a number. A mistake in the macro is reported where the macro is used, with a note at its line.

### The lists of sys/queue.h

<!-- since 0.26.0 -->

Version %VERSION% does not have this header.

<!-- /since -->

If you know the macros of `<sys/queue.h>`, include `<weavec/queue.h>` in its place. It has the same `SLIST`, `STAILQ`, `SIMPLEQ`, `LIST` and `TAILQ`, and its lists own their nodes. An insertion gives the list a node, and a removal gives it back to you:

```c accepted
#include <stdlib.h>
#include <weavec/queue.h>

struct job {
  int id;
  TAILQ_ENTRY(job) link;
};
TAILQ_HEAD(jobs, job);

void submit(struct jobs *WEAVEC_ESCAPES q, int id) {
  struct job *j = calloc(1, sizeof *j);
  if (!j)
    abort();
  j->id = id;
  TAILQ_INSERT_TAIL(q, j, link);
}

void cancel(struct jobs *q, int id) {
  struct job *j, *next;
  TAILQ_FOREACH_SAFE(j, q, link, next) {
    if (j->id == id) {
      TAILQ_REMOVE(q, j, link);
      free(j);
    }
  }
}
```

A job that you take out and forget, or free while it is in the list, does not compile:

```c rejected owner-leak
#include <stdlib.h>
#include <weavec/queue.h>

struct job {
  int id;
  TAILQ_ENTRY(job) link;
};
TAILQ_HEAD(jobs, job);

void pop(struct jobs *q) {
  struct job *j = TAILQ_FIRST(q);
  if (j)
    TAILQ_REMOVE(q, j, link);
}
```

- `submit` says `WEAVEC_ESCAPES` because the last node keeps the address of the queue's own link. `weavec fix` writes it.
- One list owns a node. If a second list only refers to nodes that another one owns, give it plain pointers of its own.
- `weavec fix` changes the include for you where a file uses the system's header, or a copy of it.

### Trees with links to the parent

`left` and `right` own the nodes below, and `parent` is a plain pointer. The usual insert and the usual rotation need nothing else:

```c accepted
struct node { struct node *WEAVEC_OWNED left, *WEAVEC_OWNED right; struct node *parent; int key; };
struct tree { struct node *WEAVEC_OWNED root; };

void insert(struct tree *t, struct node *WEAVEC_OWNED n) {
  struct node *parent = NULL, *at = t->root;
  while (at) {
    parent = at;
    at = n->key < at->key ? at->left : at->right;
  }
  n->parent = parent;
  if (!parent)
    t->root = n; // the walk ended at once, so the root is null
  else if (n->key < parent->key)
    parent->left = n;
  else
    parent->right = n;
}

static void rotate_left(struct tree *t, struct node *x) {
  struct node *y = x->right;
  if (!y)
    return;
  x->right = y->left;
  if (y->left)
    y->left->parent = x;
  y->parent = x->parent;
  if (!x->parent)
    t->root = y;
  else if (x == x->parent->left)
    x->parent->left = y;
  else
    x->parent->right = y;
  y->left = x;
  x->parent = y;
}

int key_after(struct tree *t, struct node *x) {
  rotate_left(t, x);
  return x->key;
}
```

- Between `x->right = y->left;` and `y->left = x;`, two owners name one block. No other function may be called there, and every path must reach the second assignment.
- `x` is still good after `rotate_left(t, x)`. The compiler reads the bodies in the file and sees that this one moves blocks and frees none. For a function in another file it assumes the opposite, unless the declaration says [`WEAVEC_PRESERVES`](#what-a-call-may-free).

### A collected heap

In an interpreter, one list owns every object, and the collector frees those that nothing reaches. All other pointers only refer. Say so on the struct that every object begins with:

```c accepted
struct WEAVEC_ALIASED obj { int kind; bool marked; struct obj *WEAVEC_OWNED next; };
struct env { struct obj obj; struct env *outer; int value; };
struct heap { struct obj *WEAVEC_OWNED objects; struct obj *roots[64]; size_t top; };

void collect(struct heap *h); // frees what is not reached from the roots

struct env *make_env(struct heap *h, struct env *WEAVEC_ESCAPES outer) {
  collect(h);
  struct env *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->outer = outer;
  e->obj.next = h->objects;
  h->objects = &e->obj;
  return e;
}

int nested(struct heap *h, struct env *WEAVEC_ESCAPES scope) {
  struct env *inner = make_env(h, scope); // may collect
  inner->value = scope->value + 1;        // 'scope' is still good for the rules
  return inner->value;
}
```

- `struct env` contains a `struct obj`, so it needs no annotation of its own.
- Without it, `scope` and `inner` are borrows of what `h` owns: a call that may collect ends them, and `make_env(h, inner)` is a [`call-alias`](/reference/rules/call-alias/) error, whose note proposes the annotation.
- A function that stores one says `WEAVEC_ESCAPES`, as for any pointer. `weavec fix` writes it.
- You now have to root what you still need, as in any interpreter with a collector. An object that was freed too early reads as zeros. Its memory is not reused while a pointer to it exists. The checked build stops at such a read with `heap-use-after-free`.

<!-- since 0.26.0 -->

Version %VERSION% has `WEAVEC_ALIASED` in C++ only.

<!-- /since -->

## Objects that live together

<!-- since 0.26.0 -->

Version %VERSION% does not have this header.

<!-- /since -->

The nodes of a syntax tree, or the symbols of a file, point to one another in every direction, and all go at the same time. No owner fits each of them alone. Give them to an arena, which comes with the compiler:

```c accepted
#include <weavec/arena.h>

struct expr { char op; int value; struct expr *left, *right; };

static struct expr *number(struct weavec_arena *a, int value) {
  struct expr *e = weavec_arena_new(a, struct expr);
  e->value = value;
  return e;
}

static struct expr *binary(struct weavec_arena *a, char op,
                           struct expr *WEAVEC_ESCAPES left,
                           struct expr *WEAVEC_ESCAPES right) {
  struct expr *e = weavec_arena_new(a, struct expr);
  e->op = op;
  e->left = left;
  e->right = right;
  return e;
}

int eval(const struct expr *e) {
  if (!e->left || !e->right)
    return e->value;
  return e->op == '+' ? eval(e->left) + eval(e->right)
                      : eval(e->left) * eval(e->right);
}

int seven(void) {
  struct weavec_arena a = {0};
  struct expr *six = binary(&a, '*', number(&a, 2), number(&a, 3));
  const int result = eval(binary(&a, '+', six, number(&a, 1)));
  weavec_arena_free(&a); // releases every node
  return result;
}
```

- `weavec_arena_new(&a, struct expr)` makes one object, `weavec_arena_array(&a, int, n)` an array and `weavec_arena_strdup(&a, text)` a copy of a string. All of it is zeroed.
- No result is null. The program stops when there is no memory.
- The links between the objects are plain pointers, with nothing declared. `left` and `right` are `WEAVEC_ESCAPES` because `binary` keeps them, and `weavec fix` writes that.
- In a header, say of the arena that it is `WEAVEC_PRESERVES` and `WEAVEC_LIFETIMEBOUND`, as in `struct expr *number(struct weavec_arena *WEAVEC_PRESERVES a WEAVEC_LIFETIMEBOUND, int value)`. Then a use after `weavec_arena_free` is an error in every file.
- An object may not be used after `weavec_arena_free`. The compiler tells you where it sees such a use. An arena that you forget to free is an [`owner-leak`](/reference/rules/owner-leak/) error, and `weavec fix` writes the call.

The arena is safe code itself. Each index is checked against the array an object is in, and no memory is used for two types.

## What a call may free

<!-- since 0.26.0 -->

Version %VERSION% ends them at each call of a function in another file, unless the parameter points to `const`.

<!-- /since -->

A call ends the pointers you hold into what its argument owns, because it may free that. The compiler knows better in four cases:

- **The function is in the same file.** The compiler reads its body, and sees whether it frees anything of that type.
- **The argument cannot own such an object.** After `log_user(&app->log, user)` the user is still there, wherever `log_user` is defined, if no member of a `struct log` owns a `struct user`.
- **The parameter points to `const`.** The function only reads.
- **The parameter is `WEAVEC_PRESERVES`.** The function may add to what is there, and frees none of it.

The last is for functions that make a node, add an entry or intern a name. Put it in the header, and callers keep what they hold:

```c accepted
struct symbol { char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name; int uses; };
struct symbols {
  struct symbol *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) slots;
  size_t used, room;
};
struct symbol *intern(struct symbols *WEAVEC_PRESERVES t WEAVEC_LIFETIMEBOUND,
                      const char *WEAVEC_NULL_TERMINATED name);

int uses_of_both(struct symbols *t) {
  struct symbol *first = intern(t, "first");
  struct symbol *second = intern(t, "second"); // 'first' is still good
  return first->uses + second->uses;
}
```

The compiler checks the function's body for it. The function may replace an array of pointers, such as `slots`, with a larger one: the symbols stay where they are, and only a pointer into the array itself ends. A function that frees or evicts an entry is an [`owner-path`](/reference/rules/owner-path/) error. `weavec fix` writes the annotation when it sees both files.

A struct that a header only names (`struct db;`) may own anything, so a call that is given one ends what you got from it. Take `const struct db *` in the functions that change nothing.

### Changes through another pointer

The rules follow what a function does to the pointers it is given. If `logout(r->app)` came before the last line here, that line would be a [`stale-borrow`](/reference/rules/stale-borrow/) error. A change can also arrive through another pointer to the same object, a global, or a context that a callback was given:

```c accepted
struct user { int id; };
struct app { struct user *WEAVEC_OWNED current; };
struct request { struct app *app; };
void logout(struct app *app); // frees the user

void handle(struct request *r, struct app *app) {
  const struct user *was = r->app->current;
  if (!was)
    return;
  logout(app);
  printf("bye %d\n", was->id); // prints 0 if 'r->app' is 'app'
}
```

This compiles, and it is safe: `was` can only read its own block. The fast build clears the block when it is freed, and does not reuse it while a function further up still has a pointer to it, so the program prints 0. The checked build stops there with `heap-use-after-free`.

The program is still wrong, as it would be in Java if `logout` had emptied the user. Test with the checked build to find such places, and copy what you need before the call.

<!-- since 0.26.0 -->

In version %VERSION%, a change through `r->app` is an [`owner-path`](/reference/rules/owner-path/) error, and a change through another pointer to the same object could let the fast build reuse the block.
<!-- /since -->

## Blocks that live until the program ends

A global that owns a block is `WEAVEC_OWNED`, and nothing asks you to free it before the program ends.

<!-- since 0.26.0 -->

Version %VERSION% does not have `weavec_leak`.

<!-- /since -->

If a place holds a string literal at one time and a block at another, nothing can free what it holds. When you mean the block to stay, say so with `weavec_leak`, from `weavec.h`. It takes the block over and gives you a plain pointer:

```c accepted
static const char *scheme = "file://";

int set_scheme(const char *WEAVEC_NULL_TERMINATED text) {
  char *copy = strdup(text);
  if (!copy)
    return -1;
  scheme = weavec_leak(copy);
  return 0;
}
```

It is Rust's `Box::leak`, and as easy to search for.

## Files and other handles

What `fopen` returns has an owner too, and `fclose` releases it. The local that holds it needs nothing:

```c accepted
int first_byte(const char *path) {
  FILE *in = path != NULL ? fopen(path, "rb") : stdin;
  if (in == NULL)
    return -1;
  int c = getc(in);
  if (in != stdin)
    fclose(in);
  return c;
}
```

`stdin`, `stdout` and `stderr` are always there. An owner may hold one, and need not close it. A return without the `fclose` is [`owner-leak`](/reference/rules/owner-leak/), and `getc(in)` after it, or a second `fclose`, is [`owner-moved`](/reference/rules/owner-moved/).

<!-- since 0.26.0 -->

Version %VERSION% does not follow files and other handles.

<!-- /since -->

A struct that keeps a file open says so, as it does for a block:

```c accepted
struct log {
  FILE *WEAVEC_OWNED out;
  int lines;
};

int log_close(struct log *l) {
  int status = 0;
  if (l->out != NULL && l->out != stderr)
    status = fclose(l->out);
  l->out = NULL;
  return status;
}
```

Each kind of handle goes back to its own function. The compiler knows these, and which calls make none when they fail:

| Made by                                                    | Released by                                       |
| ---------------------------------------------------------- | ------------------------------------------------- |
| `fopen`, `fdopen`, `fmemopen`, `open_memstream`, `tmpfile` | `fclose`                                          |
| `popen`                                                    | `pclose`                                          |
| `opendir`, `fdopendir`                                     | `closedir`                                        |
| `getaddrinfo`, `getifaddrs`, `if_nameindex`                | `freeaddrinfo`, `freeifaddrs`, `if_freenameindex` |
| `mmap`                                                     | `munmap`                                          |
| `asprintf`, `scandir`, `getline`, `realpath(path, NULL)`   | `free`                                            |

A library of your own says it with `WEAVEC_OWNED` on the result and the parameter: see [foreign code](/guides/foreign-code/).

## Structs that hold owners

- **Start it empty,** with `= {0}` or `calloc`, return it by value from a function, or give it to an `init` function that sets every member.
- **Copying** such a struct moves its owners to the copy, and so does passing it by value. If the original stays reachable, as an element of an array does, assign it in the next statement: `(struct item){0}`, or another element to swap the two.
- **Copying an object** is the same assignment with owners of its own after it: `*n = *item; n->name = strdup(item->name); n->next = NULL;`. The owners then stay with `item`. So they do if `item` is a pointer to `const`, and until you assign them, the members of `n` cannot be used.
- **Passing one by value** moves its owners into the call, which is right for `push(vm, v)`. A function that only looks at it says that the caller keeps them: `void show(struct value WEAVEC_BORROWED v)`. `weavec fix` writes that where a caller goes on using the struct.
- **A struct you keep by value** has no block of its own to free. Give its destructor a `WEAVEC_DROPS` parameter: it releases what is inside and leaves it null. A caller that forgets to call it gets an `owner-leak` error.
- **`const` matters.** A call that receives a non-`const` pointer to a struct may change the owners in it, so it ends your borrows from them. Take `const` in functions that only read.
- **Callbacks** carry the annotations in their type: `void (*release)(void *WEAVEC_OWNED)`.

## The address of a local

You can take the address of a local, and pass it to a function that keeps it. The compiler then puts the local on the heap, so a pointer that is kept too long still reaches only that object. `-Rpass=weavec-safe` lists the locals it moved.

Returning the address is a mistake, since the local is gone when the function returns. The compiler rejects it where it can see it ([`escape`](/reference/rules/escape/)). Where the pointer took a longer way, through a struct or a call, the program stops at the `return` with [`stack-escape`](/reference/reports/#stack-escape), in the fast build too.

## The rules behind this

[owner-moved](/reference/rules/owner-moved/), [owner-leak](/reference/rules/owner-leak/), [owner-source](/reference/rules/owner-source/), [owner-count](/reference/rules/owner-count/), [owner-path](/reference/rules/owner-path/), [owner-slot](/reference/rules/owner-slot/), [stale-borrow](/reference/rules/stale-borrow/), [call-alias](/reference/rules/call-alias/) and [escape](/reference/rules/escape/).

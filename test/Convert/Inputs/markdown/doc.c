#include "doc.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

struct block *block_new(enum block_type type) {
  struct block *b = calloc(1, sizeof(*b));
  if (b)
    b->type = type;
  return b;
}

void block_free(struct block *b) {
  while (b) {
    struct block *next = b->next;
    block_free(b->children);
    free(b->text);
    free(b->info);
    free(b);
    b = next;
  }
}

void block_append(struct block *parent, struct block *child) {
  if (parent->last)
    parent->last->next = child;
  else
    parent->children = child;
  parent->last = child;
}

struct doc *doc_new(void) {
  struct doc *d = calloc(1, sizeof(*d));
  if (!d)
    return NULL;
  d->root = block_new(BLOCK_DOCUMENT);
  if (!d->root) {
    free(d);
    return NULL;
  }
  return d;
}

void doc_free(struct doc *d) {
  if (!d)
    return;
  block_free(d->root);
  for (size_t i = 0; i < d->nrefs; i++) {
    free(d->refs[i].label);
    free(d->refs[i].url);
    free(d->refs[i].title);
  }
  free(d->refs);
  free(d);
}

static int same_label(const char *a, const char *b) {
  while (*a && *b) {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
      return 0;
    a++;
    b++;
  }
  return *a == *b;
}

const struct link_ref *doc_find_ref(const struct doc *d, const char *label) {
  for (size_t i = 0; i < d->nrefs; i++)
    if (same_label(d->refs[i].label, label))
      return &d->refs[i];
  return NULL;
}

int doc_add_ref(struct doc *d, const char *label, const char *url, const char *title) {
  struct link_ref ref = {0};

  if (doc_find_ref(d, label))
    return 0; /* the first one wins */
  if (d->nrefs == d->caprefs) {
    size_t cap = d->caprefs ? d->caprefs * 2 : 4;
    struct link_ref *refs = realloc(d->refs, cap * sizeof(*refs));
    if (!refs)
      return -1;
    d->refs = refs;
    d->caprefs = cap;
  }
  ref.label = strdup(label);
  ref.url = strdup(url);
  if (!ref.label || !ref.url)
    goto fail;
  if (title) {
    ref.title = strdup(title);
    if (!ref.title)
      goto fail;
  }
  d->refs[d->nrefs++] = ref;
  return 0;

fail:
  free(ref.label);
  free(ref.url);
  free(ref.title);
  return -1;
}

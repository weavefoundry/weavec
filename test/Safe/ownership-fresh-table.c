// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0043, amendment 163: a function that puts a block of zeros in a struct,
// for a caller that sees its body, leaves nothing in the block's elements.

#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  char *WEAVEC_OWNED tag;
};
struct nodes {
  struct node *WEAVEC_OWNED start;
};
struct doc {
  struct nodes nodes;
  char *WEAVEC_OWNED name;
};

static int nodes_init(struct nodes *s) {
  s->start = calloc(4, sizeof *s->start);
  return s->start != NULL;
}

int doc_init(struct doc *d) {
  struct nodes nodes = {NULL};
  if (!nodes_init(&nodes))
    return 0;
  char *name = malloc(8);
  if (name == NULL) {
    free(nodes.start);
    return 0;
  }
  d->nodes = nodes;
  d->name = name;
  return 1;
}

static int nodes_named(struct nodes *s) {
  s->start = calloc(1, sizeof *s->start);
  if (s->start == NULL)
    return 0;
  s->start[0].tag = strdup("root");
  return 1;
}

int forgets(void) {
  struct nodes nodes = {NULL};
  if (!nodes_named(&nodes))
    return 0;
  free(nodes.start); // expected-error {{the elements of 'nodes.start' may still own blocks when 'nodes.start' is released: 'nodes.start[i].tag' [weavec-safe:owner-leak]}}
  return 1;
}

int stores(const char *text) {
  struct nodes nodes = {NULL};
  if (!nodes_init(&nodes))
    return 0;
  nodes.start[1].tag = strdup(text);
  free(nodes.start); // expected-error {{the elements of 'nodes.start' may still own blocks when 'nodes.start' is released: 'nodes.start[i].tag' [weavec-safe:owner-leak]}}
  return 1;
}

static int nodes_maybe(struct nodes *s, int named) {
  if (named)
    return nodes_named(s);
  return nodes_init(s);
}

int either(int named) {
  struct nodes nodes = {NULL};
  if (!nodes_maybe(&nodes, named))
    return 0;
  free(nodes.start); // expected-error {{the elements of 'nodes.start' may still own blocks when 'nodes.start' is released: 'nodes.start[i].tag' [weavec-safe:owner-leak]}}
  return 1;
}

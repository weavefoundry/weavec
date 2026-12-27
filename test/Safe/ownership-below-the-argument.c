// RFC 0043 amendments 170 and 171: what a function does with the null it is
// given, and which borrows a call that is given a part of a node leaves.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct cursor {
  char *WEAVEC_OWNED leaf;
  int index;
};
static void set_leaf(struct cursor *c, char *WEAVEC_OWNED leaf) {
  free(c->leaf);
  c->leaf = leaf;
}
void cursor_free(struct cursor *WEAVEC_OWNED c) {
  set_leaf(c, NULL);
  free(c);
}
static void set_if(struct cursor *c, char *WEAVEC_OWNED leaf) {
  free(c->leaf);
  c->leaf = NULL;
  if (!leaf)
    return;
  c->index = 0;
  c->leaf = leaf;
}
void cursor_free_if(struct cursor *WEAVEC_OWNED c) {
  set_if(c, NULL);
  free(c);
}
static void set_or_make(struct cursor *c, char *WEAVEC_OWNED leaf) {
  free(c->leaf);
  if (!leaf)
    leaf = malloc(1);
  c->leaf = leaf;
}
void not_null(struct cursor *WEAVEC_OWNED c) {
  set_or_make(c, NULL);
  free(c); // expected-error {{'c->leaf' may still own its block when 'c' is released [weavec-safe:owner-leak]}}
}
void not_told(struct cursor *WEAVEC_OWNED c, char *WEAVEC_OWNED s) {
  set_leaf(c, s);
  free(c); // expected-error {{'c->leaf' may still own its block when 'c' is released [weavec-safe:owner-leak]}}
}

// A list whose nodes own handles that this file does not define.
struct index;
int index_update(struct index *ix, int key);
int index_fill(struct index *WEAVEC_OWNED *ix, int key);
struct pager;
int pager_begin(struct pager *p);
struct node {
  struct index *WEAVEC_OWNED index;
  struct node *WEAVEC_OWNED next;
  int id;
  int uses;
};
void node_free(struct node *WEAVEC_OWNED n);
struct db {
  struct pager *WEAVEC_OWNED pager;
  struct node *WEAVEC_OWNED nodes;
};
int update_each(struct db *db, int key) {
  int rc = 0;
  for (struct node *n = db->nodes; n && rc == 0; n = n->next)
    rc = index_update(n->index, key);
  return rc;
}
int fill_each(struct db *db, int key) {
  int rc = 0;
  for (struct node *n = db->nodes; n && rc == 0; n = n->next)
    rc = index_fill(&n->index, key);
  return rc;
}

// What a walk by a pointer to the links found, and a call that changes
// another member.
static int start(struct db *db) { return pager_begin(db->pager); }
int found(struct db *db, int id) {
  struct node **link = &db->nodes;
  while (*link && (*link)->id != id)
    link = &(*link)->next;
  struct node *n = *link;
  if (!n || start(db) != 0)
    return 0;
  return ++n->uses;
}
static void drop_first(struct db *db) {
  struct node *n = db->nodes;
  if (n) {
    db->nodes = n->next;
    n->next = NULL;
    node_free(n);
  }
}
int dropped(struct db *db, int id) {
  struct node **link = &db->nodes;
  while (*link && (*link)->id != id)
    link = &(*link)->next;
  struct node *n = *link;
  drop_first(db);
  if (!n)
    return 0;
  return ++n->uses; // expected-error {{'n' was taken from 'db' before the call to 'drop_first'}}
}

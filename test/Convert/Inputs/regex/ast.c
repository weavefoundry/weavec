#include "ast.h"

#include <stdlib.h>

struct node *node_new(enum node_type type) {
  struct node *n = calloc(1, sizeof(struct node));
  if (n == NULL)
    return NULL;
  n->type = type;
  return n;
}

struct node *node_pair(enum node_type type, struct node *left, struct node *right) {
  struct node *n;
  if (left == NULL || right == NULL)
    goto fail;
  n = node_new(type);
  if (n == NULL)
    goto fail;
  n->u.pair.left = left;
  n->u.pair.right = right;
  return n;
fail:
  node_free(left);
  node_free(right);
  return NULL;
}

struct node *node_repeat(struct node *body, int min, int max) {
  struct node *n = body ? node_new(NODE_REPEAT) : NULL;
  if (n == NULL) {
    node_free(body);
    return NULL;
  }
  n->u.repeat.body = body;
  n->u.repeat.min = min;
  n->u.repeat.max = max;
  return n;
}

struct node *node_group(struct node *body, int index) {
  struct node *n = body ? node_new(NODE_GROUP) : NULL;
  if (n == NULL) {
    node_free(body);
    return NULL;
  }
  n->u.group.body = body;
  n->u.group.index = index;
  return n;
}

void node_free(struct node *n) {
  if (n == NULL)
    return;
  switch (n->type) {
  case NODE_CLASS:
    free(n->u.set);
    break;
  case NODE_CAT:
  case NODE_ALT:
    node_free(n->u.pair.left);
    node_free(n->u.pair.right);
    break;
  case NODE_REPEAT:
    node_free(n->u.repeat.body);
    break;
  case NODE_GROUP:
    node_free(n->u.group.body);
    break;
  default:
    break;
  }
  free(n);
}

void charset_add(struct charset *set, unsigned char c) {
  set->bits[c >> 3] |= (unsigned char)(1u << (c & 7));
}

void charset_add_range(struct charset *set, unsigned char from, unsigned char to) {
  for (unsigned c = from; c <= to; c++)
    charset_add(set, (unsigned char)c);
}

void charset_invert(struct charset *set) {
  for (size_t i = 0; i < sizeof(set->bits); i++)
    set->bits[i] = (unsigned char)~set->bits[i];
}

int charset_has(const struct charset *set, unsigned char c) {
  return set->bits[c >> 3] >> (c & 7) & 1;
}

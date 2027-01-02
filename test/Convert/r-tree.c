// An R-tree, whose nodes are in arrays of entries: a split that copies
// them, and a removal that hands nodes to its caller (RFC 0043, amendment
// 343; RFC 0061, amendment 95).
// RUN: %convert %s
#include <float.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

enum { MAX = 4, MIN = 2 };
struct rect {
  double x0, y0, x1, y1;
};
struct node;
struct entry {
  struct rect box;
  struct node *child;
  int id;
};
struct node {
  bool leaf;
  int count;
  struct entry entries[MAX + 1];
};
struct tree {
  struct node *root;
  int height;
  int size;
};

static double area(struct rect r) { return (r.x1 - r.x0) * (r.y1 - r.y0); }
static struct rect join(struct rect a, struct rect b) {
  return (struct rect){a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0,
                       a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1};
}
static bool overlap(struct rect a, struct rect b) {
  return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}
static struct node *node_new(bool leaf) {
  struct node *n = calloc(1, sizeof *n);
  if (!n) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  n->leaf = leaf;
  return n;
}
static void node_free(struct node *n) {
  if (!n)
    return;
  if (!n->leaf)
    for (int i = 0; i < n->count; i++)
      node_free(n->entries[i].child);
  free(n);
}
static struct rect bounds(const struct node *n) {
  struct rect r = n->entries[0].box;
  for (int i = 1; i < n->count; i++)
    r = join(r, n->entries[i].box);
  return r;
}
static struct node *split(struct node *n) {
  int a = 0, b = 1;
  double worst = -DBL_MAX;
  for (int i = 0; i < n->count; i++)
    for (int j = i + 1; j < n->count; j++) {
      double waste = area(join(n->entries[i].box, n->entries[j].box)) -
                     area(n->entries[i].box) - area(n->entries[j].box);
      if (waste > worst) {
        worst = waste;
        a = i;
        b = j;
      }
    }
  struct entry all[MAX + 1];
  int total = n->count;
  for (int i = 0; i < total; i++) {
    all[i] = n->entries[i];
    n->entries[i].child = NULL;
  }
  struct node *right = node_new(n->leaf);
  n->count = 0;
  n->entries[n->count++] = all[a];
  right->entries[right->count++] = all[b];
  for (int i = 0; i < total; i++) {
    if (i == a || i == b)
      continue;
    int left = total - i;
    struct node *to;
    if (n->count + left <= MIN)
      to = n;
    else if (right->count + left <= MIN)
      to = right;
    else {
      double ga = area(join(bounds(n), all[i].box)) - area(bounds(n));
      double gb = area(join(bounds(right), all[i].box)) - area(bounds(right));
      to = ga <= gb ? n : right;
    }
    to->entries[to->count++] = all[i];
  }
  return right;
}
static struct node *insert_at(struct node *n, struct rect box, int id) {
  if (n->leaf) {
    n->entries[n->count++] = (struct entry){.box = box, .id = id};
  } else {
    int best = 0;
    double least = DBL_MAX;
    for (int i = 0; i < n->count; i++) {
      double grow =
          area(join(n->entries[i].box, box)) - area(n->entries[i].box);
      if (grow < least) {
        least = grow;
        best = i;
      }
    }
    struct node *child = n->entries[best].child;
    struct node *more = insert_at(child, box, id);
    n->entries[best].box = bounds(child);
    if (more) {
      struct entry *e = &n->entries[n->count++];
      e->box = bounds(more);
      e->child = more;
    }
  }
  return n->count > MAX ? split(n) : NULL;
}
static void tree_insert(struct tree *t, struct rect box, int id) {
  if (!t->root) {
    t->root = node_new(true);
    t->height = 1;
  }
  struct node *more = insert_at(t->root, box, id);
  if (more) {
    struct node *root = node_new(false);
    root->entries[0].box = bounds(t->root);
    root->entries[0].child = t->root;
    root->entries[1].box = bounds(more);
    root->entries[1].child = more;
    root->count = 2;
    t->root = root;
    t->height++;
  }
  t->size++;
}
static int search(const struct node *n, struct rect box, int *ids, int max,
                  int found) {
  for (int i = 0; n && i < n->count; i++) {
    if (!overlap(n->entries[i].box, box))
      continue;
    if (!n->leaf)
      found = search(n->entries[i].child, box, ids, max, found);
    else if (found < max)
      ids[found++] = n->entries[i].id;
  }
  return found;
}
/* Takes the entry out; nodes that got too small go to `orphans`. */
static bool remove_at(struct node *n, struct rect box, int id,
                      struct node **orphans, int *norphans) {
  for (int i = 0; i < n->count; i++) {
    if (!overlap(n->entries[i].box, box))
      continue;
    if (n->leaf) {
      if (n->entries[i].id != id)
        continue;
      n->entries[i] = n->entries[--n->count];
      return true;
    }
    struct node *child = n->entries[i].child;
    if (!remove_at(child, box, id, orphans, norphans))
      continue;
    if (child->count < MIN) {
      orphans[(*norphans)++] = child;
      n->entries[i] = n->entries[--n->count];
      n->entries[n->count].child = NULL;
    } else
      n->entries[i].box = bounds(child);
    return true;
  }
  return false;
}
static void reinsert(struct tree *t, struct node *n) {
  for (int i = 0; i < n->count; i++) {
    if (n->leaf) {
      tree_insert(t, n->entries[i].box, n->entries[i].id);
      t->size--;
    } else {
      reinsert(t, n->entries[i].child);
      n->entries[i].child = NULL;
    }
  }
  free(n);
}
static bool tree_remove(struct tree *t, struct rect box, int id) {
  struct node *orphans[32];
  int n = 0;
  if (!t->root || !remove_at(t->root, box, id, orphans, &n))
    return false;
  t->size--;
  while (t->root && !t->root->leaf && t->root->count <= 1) {
    struct node *old = t->root;
    t->root = old->count ? old->entries[0].child : NULL;
    t->height--;
    free(old);
  }
  for (int i = 0; i < n; i++)
    reinsert(t, orphans[i]);
  return true;
}
int main(void) {
  struct tree t = {0};
  for (int i = 0; i < 40; i++) {
    double x = (i * 37) % 100, y = (i * 53) % 90;
    tree_insert(&t, (struct rect){x, y, x + 4, y + 3}, i);
  }
  int ids[40];
  int n = search(t.root, (struct rect){20, 20, 45, 50}, ids, 40, 0);
  long sum = 0;
  for (int i = 0; i < n; i++)
    sum += ids[i];
  printf("%d entries, height %d, %d found, sum %ld\n", t.size, t.height, n,
         sum);
  for (int i = 0; i < 40; i += 2) {
    double x = (i * 37) % 100, y = (i * 53) % 90;
    if (!tree_remove(&t, (struct rect){x, y, x + 4, y + 3}, i))
      printf("lost %d\n", i);
  }
  n = search(t.root, (struct rect){0, 0, 200, 200}, ids, 40, 0);
  sum = 0;
  for (int i = 0; i < n; i++)
    sum += ids[i];
  printf("%d entries, height %d, %d found, sum %ld\n", t.size, t.height, n,
         sum);
  node_free(t.root);
  return 0;
}

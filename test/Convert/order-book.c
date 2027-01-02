// An order book: two trees of price levels with pointers to the parents, a
// list of orders in each, and a table of orders by number.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum side { BUY, SELL };
struct level;
struct order {
  int id, quantity;
  struct order *prev, *next;
  struct level *level;
  struct order *chain;
};
struct level {
  int price, total;
  struct order *first, *last;
  struct level *left, *right, *up;
  enum side side;
};
enum { SLOTS = 16 };
struct book {
  struct level *roots[2];
  struct order *ids[SLOTS];
  long traded;
  int trades;
};

static struct level *best(const struct book *b, enum side s) {
  struct level *l = b->roots[s];
  if (!l)
    return NULL;
  while (s == BUY ? l->right : l->left)
    l = s == BUY ? l->right : l->left;
  return l;
}
static struct level *level_at(struct book *b, enum side s, int price) {
  struct level **at = &b->roots[s], *up = NULL;
  while (*at && (*at)->price != price) {
    up = *at;
    at = price < up->price ? &up->left : &up->right;
  }
  if (!*at) {
    struct level *l = calloc(1, sizeof *l);
    if (!l)
      return NULL;
    l->price = price;
    l->side = s;
    l->up = up;
    *at = l;
  }
  return *at;
}
static void level_remove(struct book *b, struct level *l) {
  struct level **at = !l->up             ? &b->roots[l->side]
                      : l->up->left == l ? &l->up->left
                                         : &l->up->right;
  if (l->left && l->right) {
    struct level *low = l->right;
    while (low->left)
      low = low->left;
    if (low->up != l) {
      low->up->left = low->right;
      if (low->right)
        low->right->up = low->up;
      low->right = l->right;
      low->right->up = low;
    }
    low->left = l->left;
    low->left->up = low;
    low->up = l->up;
    *at = low;
  } else {
    struct level *child = l->left ? l->left : l->right;
    if (child)
      child->up = l->up;
    *at = child;
  }
  free(l);
}
static void order_remove(struct book *b, struct order *o) {
  struct level *l = o->level;
  struct order **at = &b->ids[o->id % SLOTS];
  while (*at != o)
    at = &(*at)->chain;
  *at = o->chain;
  if (o->prev)
    o->prev->next = o->next;
  else
    l->first = o->next;
  if (o->next)
    o->next->prev = o->prev;
  else
    l->last = o->prev;
  l->total -= o->quantity;
  free(o);
  if (!l->first)
    level_remove(b, l);
}
static int match(struct book *b, enum side s, int price, int quantity) {
  struct level *l;
  while (quantity > 0 && (l = best(b, s == BUY ? SELL : BUY)) &&
         (s == BUY ? l->price <= price : l->price >= price)) {
    struct order *o = l->first;
    int n = o->quantity < quantity ? o->quantity : quantity;
    printf("trade %d at %d with #%d\n", n, l->price, o->id);
    b->traded += (long)n * l->price;
    b->trades++;
    quantity -= n;
    o->quantity -= n;
    l->total -= n;
    if (o->quantity == 0)
      order_remove(b, o);
  }
  return quantity;
}
static bool place(struct book *b, int id, enum side s, int price,
                  int quantity) {
  quantity = match(b, s, price, quantity);
  if (!quantity)
    return true;
  struct level *l = level_at(b, s, price);
  struct order *o = malloc(sizeof *o);
  if (!l || !o) {
    free(o);
    return false;
  }
  *o = (struct order){
      .id = id, .quantity = quantity, .level = l, .prev = l->last};
  if (l->last)
    l->last->next = o;
  else
    l->first = o;
  l->last = o;
  l->total += quantity;
  o->chain = b->ids[id % SLOTS];
  b->ids[id % SLOTS] = o;
  return true;
}
static bool cancel(struct book *b, int id) {
  for (struct order *o = b->ids[id % SLOTS]; o; o = o->chain)
    if (o->id == id) {
      order_remove(b, o);
      return true;
    }
  return false;
}
static void show(const struct level *l) {
  if (!l)
    return;
  show(l->left);
  printf(" %d:%d", l->price, l->total);
  for (const struct order *o = l->first; o; o = o->next)
    printf("%s#%d", o == l->first ? "(" : " ", o->id);
  printf(")");
  show(l->right);
}
static void print(const struct book *b) {
  printf("buy ");
  show(b->roots[BUY]);
  printf("\nsell");
  show(b->roots[SELL]);
  printf("\n");
}
int main(void) {
  struct book b = {0};
  int id = 1;
  const int orders[][3] = {{BUY, 100, 5},  {BUY, 98, 7},   {BUY, 101, 2},
                           {SELL, 105, 4}, {SELL, 103, 6}, {SELL, 107, 1},
                           {BUY, 100, 3},  {SELL, 104, 2}};
  for (size_t i = 0; i < sizeof orders / sizeof *orders; i++)
    if (!place(&b, id++, orders[i][0], orders[i][1], orders[i][2]))
      return 1;
  print(&b);
  if (!place(&b, id++, SELL, 99, 9))
    return 1;
  print(&b);
  bool one = cancel(&b, 5), two = cancel(&b, 5);
  printf("%d %d\n", one, two);
  if (!place(&b, id++, BUY, 110, 20))
    return 1;
  print(&b);
  printf("%d trades, %ld\n", b.trades, b.traded);
  for (int s = BUY; s <= SELL; s++)
    while (b.roots[s])
      order_remove(&b, b.roots[s]->first);
  print(&b);
  return 0;
}

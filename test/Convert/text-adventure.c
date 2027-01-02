// A text adventure world: rooms joined by named exits, items that move
// between rooms and the player, and a journal of what happened.
// RUN: %convert %s
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Item {
  char *name;
  int weight;
  struct Item *next;
} Item;

typedef struct Room Room;
typedef struct Exit {
  char *name;
  Room *to;
  struct Exit *next;
} Exit;
struct Room {
  char *name;
  Item *items;
  Exit *exits;
  bool seen;
};
typedef struct World {
  Room **rooms;
  size_t count, cap;
  Room *here;
  Item *bag;
  char **journal;
  size_t lines;
} World;

static void *grab(void *p) {
  if (!p) {
    fputs("no memory\n", stderr);
    exit(1);
  }
  return p;
}
static char *copy(const char *s) { return grab(strdup(s)); }

static void note(World *w, const char *format, ...) {
  char line[128];
  va_list ap;
  va_start(ap, format);
  vsnprintf(line, sizeof line, format, ap);
  va_end(ap);
  w->journal = grab(realloc(w->journal, (w->lines + 1) * sizeof *w->journal));
  w->journal[w->lines++] = copy(line);
}

static Room *find(World *w, const char *name) {
  for (size_t i = 0; i < w->count; i++)
    if (strcmp(w->rooms[i]->name, name) == 0)
      return w->rooms[i];
  return NULL;
}
static Room *room(World *w, const char *name) {
  Room *r = find(w, name);
  if (r)
    return r;
  if (w->count == w->cap) {
    w->cap = w->cap ? w->cap * 2 : 2;
    w->rooms = grab(realloc(w->rooms, w->cap * sizeof *w->rooms));
  }
  r = grab(calloc(1, sizeof *r));
  r->name = copy(name);
  w->rooms[w->count++] = r;
  return r;
}
static void join(World *w, const char *from, const char *by, const char *to) {
  Room *a = room(w, from), *b = room(w, to);
  Exit *e = grab(malloc(sizeof *e));
  e->name = copy(by);
  e->to = b;
  e->next = a->exits;
  a->exits = e;
}
static void place(World *w, const char *where, const char *name, int weight) {
  Item *it = grab(malloc(sizeof *it));
  it->name = copy(name);
  it->weight = weight;
  Room *r = room(w, where);
  Item **at = &r->items;
  while (*at && strcmp((*at)->name, name) < 0)
    at = &(*at)->next;
  it->next = *at;
  *at = it;
}
static Item *take_from(Item **list, const char *name) {
  for (Item **at = list; *at; at = &(*at)->next)
    if (strcmp((*at)->name, name) == 0) {
      Item *found = *at;
      *at = found->next;
      found->next = NULL;
      return found;
    }
  return NULL;
}
static int load(const Item *list) {
  int total = 0;
  for (; list; list = list->next)
    total += list->weight;
  return total;
}
static void look(World *w) {
  Room *r = w->here;
  printf("%s%s\n", r->name, r->seen ? " (again)" : "");
  r->seen = true;
  for (const Item *i = r->items; i; i = i->next)
    printf("  there is a %s\n", i->name);
  for (const Exit *e = r->exits; e; e = e->next)
    printf("  %s leads to %s\n", e->name, e->to->name);
}
static void act(World *w, const char *line) {
  char verb[16], what[32] = "";
  if (sscanf(line, "%15s %31s", verb, what) < 1)
    return;
  if (strcmp(verb, "go") == 0) {
    for (Exit *e = w->here->exits; e; e = e->next)
      if (strcmp(e->name, what) == 0) {
        note(w, "went %s from %s", what, w->here->name);
        w->here = e->to;
        look(w);
        return;
      }
    printf("no way %s\n", what);
  } else if (strcmp(verb, "take") == 0) {
    Item *got = take_from(&w->here->items, what);
    if (!got) {
      printf("no %s here\n", what);
    } else if (load(w->bag) + got->weight > 10) {
      printf("%s is too heavy\n", got->name);
      got->next = w->here->items;
      w->here->items = got;
    } else {
      got->next = w->bag;
      w->bag = got;
      note(w, "took %s", got->name);
    }
  } else if (strcmp(verb, "drop") == 0) {
    Item *had = take_from(&w->bag, what);
    if (had) {
      had->next = w->here->items;
      w->here->items = had;
      note(w, "dropped %s", what);
    }
  } else if (strcmp(verb, "eat") == 0) {
    Item *food = take_from(&w->bag, what);
    if (food) {
      note(w, "ate %s", food->name);
      free(food->name);
      free(food);
    } else
      puts("nothing to eat");
  } else if (strcmp(verb, "look") == 0)
    look(w);
  else
    printf("%c%s?\n", toupper((unsigned char)verb[0]), verb + 1);
}
static void items_free(Item *i) {
  while (i) {
    Item *next = i->next;
    free(i->name);
    free(i);
    i = next;
  }
}
static void world_free(World *w) {
  for (size_t i = 0; i < w->count; i++) {
    Room *r = w->rooms[i];
    items_free(r->items);
    for (Exit *e = r->exits, *n; e; e = n) {
      n = e->next;
      free(e->name);
      free(e);
    }
    free(r->name);
    free(r);
  }
  free(w->rooms);
  items_free(w->bag);
  for (size_t i = 0; i < w->lines; i++)
    free(w->journal[i]);
  free(w->journal);
}
int main(void) {
  World w = {0};
  join(&w, "hall", "north", "kitchen");
  join(&w, "kitchen", "south", "hall");
  join(&w, "hall", "down", "cellar");
  join(&w, "cellar", "up", "hall");
  place(&w, "kitchen", "knife", 1);
  place(&w, "kitchen", "apple", 1);
  place(&w, "cellar", "anvil", 50);
  place(&w, "hall", "lamp", 4);
  w.here = room(&w, "hall");
  static const char *const script[] = {
      "look",      "take lamp",  "go north",    "take apple", "take knife",
      "eat apple", "eat apple",  "drop lamp",   "look",       "go south",
      "go down",   "take anvil", "go sideways", "sing"};
  for (size_t i = 0; i < sizeof script / sizeof *script; i++) {
    printf("> %s\n", script[i]);
    act(&w, script[i]);
  }
  for (size_t i = 0; i < w.lines; i++)
    printf("%zu. %s\n", i + 1, w.journal[i]);
  world_free(&w);
}

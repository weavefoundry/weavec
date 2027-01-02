// A cache of glyphs on pages, each with a skyline: a span goes in front of
// the one that a walk found best (RFC 0043, amendment 344).
// RUN: %convert %s
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE = 32, MAX_PAGES = 2, BUCKETS = 16 };
struct span {
  int x, y, width;
  struct span *next;
};
struct page {
  unsigned char *pixels;
  struct span *skyline;
  unsigned long used;
  struct page *next;
  int glyphs;
  int id;
};
struct glyph {
  uint32_t key;
  int x, y, w, h;
  struct page *page;
  struct glyph *next;
};
struct cache {
  struct glyph *buckets[BUCKETS];
  struct page *pages;
  int npages, next_id;
  unsigned long clock;
  int hits, misses, evictions;
};
static struct page *page_new(int id) {
  struct page *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  p->pixels = calloc(PAGE, PAGE);
  p->skyline = malloc(sizeof *p->skyline);
  if (!p->pixels || !p->skyline) {
    free(p->pixels);
    free(p->skyline);
    free(p);
    return NULL;
  }
  *p->skyline = (struct span){.x = 0, .y = 0, .width = PAGE};
  p->id = id;
  return p;
}
static void page_free(struct page *p) {
  while (p->skyline) {
    struct span *next = p->skyline->next;
    free(p->skyline);
    p->skyline = next;
  }
  free(p->pixels);
  free(p);
}
/* The height at which a box of `w` would stand on `s`, or -1. */
static int fits(const struct span *s, int w, int h) {
  if (s->x + w > PAGE)
    return -1;
  int y = 0, left = w;
  for (; left > 0; s = s->next) {
    if (!s)
      return -1;
    if (s->y > y)
      y = s->y;
    if (y + h > PAGE)
      return -1;
    left -= s->width;
  }
  return y;
}
static bool place(struct page *p, int w, int h, int *x, int *y) {
  struct span *best = NULL;
  int low = INT_MAX;
  for (struct span *s = p->skyline; s; s = s->next) {
    int at = fits(s, w, h);
    if (at >= 0 && at < low) {
      low = at;
      best = s;
    }
  }
  if (!best)
    return false;
  struct span *top = malloc(sizeof *top);
  if (!top)
    return false;
  *x = best->x;
  *y = low;
  *top = (struct span){.x = best->x, .y = low + h, .width = w};
  struct span **link = &p->skyline;
  while (*link != best)
    link = &(*link)->next;
  top->next = best;
  *link = top;
  int left = w;
  while (left > 0) {
    struct span *under = top->next;
    if (under->width <= left) {
      left -= under->width;
      top->next = under->next;
      free(under);
    } else {
      under->x += left;
      under->width -= left;
      left = 0;
    }
  }
  while (top->next && top->next->y == top->y) {
    struct span *same = top->next;
    top->width += same->width;
    top->next = same->next;
    free(same);
  }
  return true;
}
static void forget_page(struct cache *c, const struct page *page) {
  for (int i = 0; i < BUCKETS; i++) {
    struct glyph **at = &c->buckets[i];
    while (*at) {
      struct glyph *g = *at;
      if (g->page == page) {
        *at = g->next;
        free(g);
      } else
        at = &g->next;
    }
  }
}
static void evict(struct cache *c) {
  struct page **oldest = NULL;
  for (struct page **at = &c->pages; *at; at = &(*at)->next)
    if (!oldest || (*at)->used < (*oldest)->used)
      oldest = at;
  if (!oldest)
    return;
  struct page *page = *oldest;
  forget_page(c, page);
  *oldest = page->next;
  printf("page %d goes with %d glyphs\n", page->id, page->glyphs);
  page_free(page);
  c->npages--;
  c->evictions++;
}
static struct glyph *lookup(struct cache *c, uint32_t key) {
  for (struct glyph *g = c->buckets[key % BUCKETS]; g; g = g->next)
    if (g->key == key)
      return g;
  return NULL;
}
static struct glyph *glyph_get(struct cache *c, uint32_t key) {
  c->clock++;
  struct glyph *g = lookup(c, key);
  if (g) {
    c->hits++;
    g->page->used = c->clock;
    return g;
  }
  c->misses++;
  int w = 3 + key % 7, h = 5 + key % 5, x = 0, y = 0;
  struct page *page = c->pages;
  while (page && !place(page, w, h, &x, &y))
    page = page->next;
  if (!page) {
    if (c->npages == MAX_PAGES)
      evict(c);
    page = page_new(c->next_id++);
    if (!page)
      return NULL;
    page->next = c->pages;
    c->pages = page;
    c->npages++;
    if (!place(page, w, h, &x, &y))
      return NULL;
  }
  g = calloc(1, sizeof *g);
  if (!g)
    return NULL;
  *g = (struct glyph){.key = key,
                      .x = x,
                      .y = y,
                      .w = w,
                      .h = h,
                      .page = page,
                      .next = c->buckets[key % BUCKETS]};
  c->buckets[key % BUCKETS] = g;
  for (int i = 0; i < h; i++)
    memset(page->pixels + (y + i) * PAGE + x, 1 + key % 200, w);
  page->used = c->clock;
  page->glyphs++;
  return g;
}
static void cache_end(struct cache *c) {
  while (c->pages) {
    struct page *p = c->pages;
    c->pages = p->next;
    forget_page(c, p);
    page_free(p);
  }
}
int main(void) {
  struct cache c = {0};
  const char *text = "the quick brown fox jumps over the lazy dog, THE QUICK "
                     "BROWN FOX JUMPS OVER THE LAZY DOG. 0123456789 the end";
  long pen = 0;
  int status = 0;
  for (const char *p = text; *p && !status; p++) {
    struct glyph *g = glyph_get(&c, (uint32_t)(unsigned char)*p);
    if (g)
      pen += g->w + g->x % 2;
    else
      status = 1;
  }
  int filled = 0;
  for (struct page *p = c.pages; p; p = p->next)
    for (int i = 0; i < PAGE * PAGE; i++)
      filled += p->pixels[i] != 0;
  printf("pen %ld, %d hits, %d misses, %d evictions, %d pixels\n", pen, c.hits,
         c.misses, c.evictions, filled);
  cache_end(&c);
  return status;
}

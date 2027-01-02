// A list that is linked both ways, whose nodes come and go at both ends (RFC
// 0043, amendments 152 and 153).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct page {
  char *title;
  struct page *next, *prev;
};
struct history {
  struct page *newest, *oldest;
  int count, limit;
};

static struct page *page_new(const char *title) {
  struct page *p = malloc(sizeof *p);
  if (!p)
    return NULL;
  p->title = strdup(title);
  if (!p->title) {
    free(p);
    return NULL;
  }
  p->next = p->prev = NULL;
  return p;
}

static void page_free(struct page *p) {
  free(p->title);
  free(p);
}

static void forget_oldest(struct history *h) {
  struct page *last = h->oldest;
  if (last == NULL)
    return;
  h->oldest = last->prev;
  if (h->oldest)
    h->oldest->next = NULL;
  else
    h->newest = NULL;
  h->count--;
  page_free(last);
}

static int visit(struct history *h, const char *title) {
  struct page *p = page_new(title);
  if (!p)
    return -1;
  p->next = h->newest;
  if (h->newest)
    h->newest->prev = p;
  else
    h->oldest = p;
  h->newest = p;
  if (++h->count > h->limit)
    forget_oldest(h);
  return 0;
}

static int visit_before(struct history *h, const char *title) {
  struct page *p = page_new(title);
  if (!p)
    return -1;
  p->prev = h->oldest;
  if (h->oldest)
    h->oldest->next = p;
  else
    h->newest = p;
  h->oldest = p;
  h->count++;
  return 0;
}

static struct page *back(struct history *h) {
  struct page *p = h->newest;
  if (!p)
    return NULL;
  h->newest = p->next;
  if (h->newest)
    h->newest->prev = NULL;
  else
    h->oldest = NULL;
  p->next = NULL;
  h->count--;
  return p;
}

static void print(const struct history *h) {
  for (const struct page *p = h->newest; p; p = p->next)
    printf("%s ", p->title);
  printf("|");
  for (const struct page *p = h->oldest; p; p = p->prev)
    printf(" %s", p->title);
  printf(" (%d)\n", h->count);
}

int main(void) {
  struct history h = {NULL, NULL, 0, 3};
  const char *titles[] = {"index", "about", "news", "contact", "help"};
  if (visit_before(&h, "start"))
    return 1;
  for (int i = 0; i < 5; i++) {
    if (visit(&h, titles[i]))
      abort();
    print(&h);
  }
  struct page *p = back(&h);
  if (p) {
    printf("back from %s\n", p->title);
    page_free(p);
  }
  print(&h);
  if (visit_before(&h, "old"))
    abort();
  print(&h);
  while (h.count > 0)
    forget_oldest(&h);
  print(&h);
  return 0;
}

// A list of tasks with tags, saved to a file and loaded again.
// RUN: %convert %s
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  int id;
  bool done;
  char *title;
  char **tags;
  size_t tag_count;
} item;

typedef struct {
  item *items;
  size_t count;
  size_t capacity;
  int next_id;
} todo_list;

static void *xmalloc(size_t n) {
  void *p = malloc(n);
  if (!p) { perror("malloc"); exit(EXIT_FAILURE); }
  return p;
}
static char *xstrdup(const char *s) {
  size_t n = strlen(s) + 1;
  char *copy = xmalloc(n);
  memcpy(copy, s, n);
  return copy;
}

static void item_clear(item *it) {
  free(it->title);
  for (size_t i = 0; i < it->tag_count; i++) free(it->tags[i]);
  free(it->tags);
  memset(it, 0, sizeof(*it));
}

static item *todo_add(todo_list *l, const char *title) {
  if (l->count == l->capacity) {
    size_t cap = l->capacity ? l->capacity * 2 : 4;
    item *grown = realloc(l->items, cap * sizeof(*grown));
    if (!grown) return NULL;
    l->items = grown;
    l->capacity = cap;
  }
  item *it = &l->items[l->count++];
  memset(it, 0, sizeof(*it));
  it->id = ++l->next_id;
  it->title = xstrdup(title);
  return it;
}

static bool item_tag(item *it, const char *tag) {
  for (size_t i = 0; i < it->tag_count; i++)
    if (strcmp(it->tags[i], tag) == 0) return false;
  char **tags = realloc(it->tags, (it->tag_count + 1) * sizeof(*tags));
  if (!tags) return false;
  it->tags = tags;
  it->tags[it->tag_count++] = xstrdup(tag);
  return true;
}

static item *todo_find(todo_list *l, int id) {
  for (size_t i = 0; i < l->count; i++)
    if (l->items[i].id == id) return &l->items[i];
  return NULL;
}

static bool todo_remove(todo_list *l, int id) {
  item *it = todo_find(l, id);
  if (!it) return false;
  item_clear(it);
  size_t index = (size_t)(it - l->items);
  memmove(it, it + 1, (l->count - index - 1) * sizeof(*it));
  l->count--;
  return true;
}

static void todo_free(todo_list *l) {
  for (size_t i = 0; i < l->count; i++) item_clear(&l->items[i]);
  free(l->items);
  l->items = NULL;
  l->count = l->capacity = 0;
}

static int save(const todo_list *l, const char *path) {
  FILE *f = fopen(path, "w");
  if (!f) return -errno;
  for (size_t i = 0; i < l->count; i++) {
    const item *it = &l->items[i];
    fprintf(f, "%d|%d|%s|", it->id, it->done, it->title);
    for (size_t t = 0; t < it->tag_count; t++) fprintf(f, "%s%s", t ? "," : "", it->tags[t]);
    fputc('\n', f);
  }
  if (fclose(f) != 0) return -errno;
  return 0;
}

static int load(todo_list *l, const char *path) {
  FILE *f = fopen(path, "r");
  if (!f) return -errno;
  char line[256];
  while (fgets(line, sizeof(line), f)) {
    line[strcspn(line, "\n")] = '\0';
    char *save_ptr = NULL;
    char *id = strtok_r(line, "|", &save_ptr);
    char *done = strtok_r(NULL, "|", &save_ptr);
    char *title = strtok_r(NULL, "|", &save_ptr);
    char *tags = strtok_r(NULL, "|", &save_ptr);
    if (!id || !done || !title) continue;
    item *it = todo_add(l, title);
    if (!it) { fclose(f); return -ENOMEM; }
    it->id = atoi(id);
    it->done = atoi(done) != 0;
    if (l->next_id < it->id) l->next_id = it->id;
    if (tags) {
      char *tag_save = NULL;
      for (char *t = strtok_r(tags, ",", &tag_save); t; t = strtok_r(NULL, ",", &tag_save)) item_tag(it, t);
    }
  }
  fclose(f);
  return 0;
}

static int by_title(const void *a, const void *b) {
  const item *x = a, *y = b;
  return strcmp(x->title, y->title);
}

int main(void) {
  todo_list list = {0};
  const char *titles[] = {"write tests", "buy milk", "fix bug", "call home"};
  for (size_t i = 0; i < 4; i++) {
    item *it = todo_add(&list, titles[i]);
    if (!it) return 1;
    item_tag(it, i % 2 ? "life" : "work");
    if (i == 2) item_tag(it, "urgent");
    if (i == 2 && !item_tag(it, "urgent")) puts("already tagged");
  }
  item *bug = todo_find(&list, 3);
  if (bug) bug->done = true;
  todo_remove(&list, 2);
  if (!todo_remove(&list, 42)) puts("no item 42");
  char path[] = "/tmp/todoXXXXXX";
  int fd = mkstemp(path);
  if (fd < 0) return 1;
  int rc = save(&list, path);
  todo_list copy = {0};
  if (rc == 0) rc = load(&copy, path);
  remove(path);
  if (rc != 0) printf("error: %s\n", strerror(-rc));
  qsort(copy.items, copy.count, sizeof(*copy.items), by_title);
  for (size_t i = 0; i < copy.count; i++)
    printf("[%c] %d %s (%zu)\n", copy.items[i].done ? 'x' : ' ', copy.items[i].id, copy.items[i].title, copy.items[i].tag_count);
  todo_free(&list);
  todo_free(&copy);
  return 0;
}

// An in-memory file system: a node leaves its directory by a function that
// returns it, goes into another in order, and the root is in no list (RFC 0043,
// amendments 257 and 258).
// RUN: %convert %s
// An in-memory file system: directories as trees, paths, rename, remove, walk.
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum kind { K_FILE, K_DIR };

typedef struct node {
  char *name;
  enum kind kind;
  struct node *parent;
  struct node *child; // first child of a directory
  struct node *sibling;
  char *bytes;
  size_t size, cap;
} node;

typedef struct fs {
  node *root;
  size_t files, dirs, total;
} fs;

static node *node_new(const char *name, size_t len, enum kind kind) {
  node *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->name = malloc(len + 1);
  if (!n->name) {
    free(n);
    return NULL;
  }
  memcpy(n->name, name, len);
  n->name[len] = '\0';
  n->kind = kind;
  return n;
}

static void node_free(node *n) {
  if (!n)
    return;
  node *c = n->child;
  while (c) {
    node *next = c->sibling;
    node_free(c);
    c = next;
  }
  free(n->bytes);
  free(n->name);
  free(n);
}

fs *fs_new(void) {
  fs *f = calloc(1, sizeof *f);
  if (!f)
    return NULL;
  f->root = node_new("", 0, K_DIR);
  if (!f->root) {
    free(f);
    return NULL;
  }
  f->dirs = 1;
  return f;
}

void fs_free(fs *f) {
  if (!f)
    return;
  node_free(f->root);
  free(f);
}

static node *find_child(node *dir, const char *name, size_t len) {
  for (node *c = dir->child; c; c = c->sibling)
    if (strncmp(c->name, name, len) == 0 && c->name[len] == '\0')
      return c;
  return NULL;
}

static node *lookup(fs *f, const char *path) {
  node *at = f->root;
  while (*path) {
    while (*path == '/')
      path++;
    size_t len = strcspn(path, "/");
    if (len == 0)
      break;
    if (at->kind != K_DIR)
      return NULL;
    if (len == 2 && path[0] == '.' && path[1] == '.') {
      if (at->parent)
        at = at->parent;
    } else {
      at = find_child(at, path, len);
      if (!at)
        return NULL;
    }
    path += len;
  }
  return at;
}

// Splits `path` in the directory it names and the last name.
static node *lookup_parent(fs *f, const char *path, const char **last) {
  const char *slash = strrchr(path, '/');
  if (!slash) {
    *last = path;
    return f->root;
  }
  char *dir = malloc((size_t)(slash - path) + 1);
  if (!dir)
    return NULL;
  memcpy(dir, path, (size_t)(slash - path));
  dir[slash - path] = '\0';
  node *n = lookup(f, dir);
  free(dir);
  *last = slash + 1;
  return n;
}

static void attach(node *dir, node *n) {
  node **at = &dir->child;
  while (*at && strcmp((*at)->name, n->name) < 0)
    at = &(*at)->sibling;
  n->sibling = *at;
  n->parent = dir;
  *at = n;
}

static node *detach(node *n) {
  node **at = &n->parent->child;
  while (*at != n)
    at = &(*at)->sibling;
  *at = n->sibling;
  n->sibling = NULL;
  n->parent = NULL;
  return n;
}

int fs_mkdir(fs *f, const char *path) {
  const char *last;
  node *dir = lookup_parent(f, path, &last);
  if (!dir || dir->kind != K_DIR)
    return -ENOENT;
  if (find_child(dir, last, strlen(last)))
    return -EEXIST;
  node *n = node_new(last, strlen(last), K_DIR);
  if (!n)
    return -ENOMEM;
  attach(dir, n);
  f->dirs++;
  return 0;
}

int fs_append(fs *f, const char *path, const void *data, size_t size) {
  const char *last;
  node *dir = lookup_parent(f, path, &last);
  if (!dir || dir->kind != K_DIR)
    return -ENOENT;
  node *n = find_child(dir, last, strlen(last));
  if (!n) {
    n = node_new(last, strlen(last), K_FILE);
    if (!n)
      return -ENOMEM;
    attach(dir, n);
    f->files++;
  }
  if (n->kind != K_FILE)
    return -EISDIR;
  if (n->size + size > n->cap) {
    size_t cap = n->cap ? n->cap * 2 : 16;
    while (cap < n->size + size)
      cap *= 2;
    char *bytes = realloc(n->bytes, cap);
    if (!bytes)
      return -ENOMEM;
    n->bytes = bytes;
    n->cap = cap;
  }
  memcpy(n->bytes + n->size, data, size);
  n->size += size;
  f->total += size;
  return 0;
}

static void count_removed(fs *f, const node *n) {
  if (n->kind == K_FILE) {
    f->files--;
    f->total -= n->size;
  } else {
    f->dirs--;
    for (const node *c = n->child; c; c = c->sibling)
      count_removed(f, c);
  }
}

int fs_remove(fs *f, const char *path, bool recursive) {
  node *n = lookup(f, path);
  if (!n)
    return -ENOENT;
  if (n == f->root)
    return -EBUSY;
  if (n->kind == K_DIR && n->child && !recursive)
    return -ENOTEMPTY;
  count_removed(f, n);
  node_free(detach(n));
  return 0;
}

int fs_rename(fs *f, const char *from, const char *to) {
  node *n = lookup(f, from);
  if (!n)
    return -ENOENT;
  if (n == f->root)
    return -EBUSY;
  const char *last;
  node *dir = lookup_parent(f, to, &last);
  if (!dir || dir->kind != K_DIR)
    return -ENOENT;
  for (node *up = dir; up; up = up->parent)
    if (up == n)
      return -EINVAL;
  if (find_child(dir, last, strlen(last)))
    return -EEXIST;
  char *name = strdup(last);
  if (!name)
    return -ENOMEM;
  detach(n);
  free(n->name);
  n->name = name;
  attach(dir, n);
  return 0;
}

typedef int (*visitor)(const node *n, int depth, void *data);

static int walk(const node *n, int depth, visitor visit, void *data) {
  int r = visit(n, depth, data);
  if (r)
    return r;
  for (const node *c = n->child; c; c = c->sibling)
    if ((r = walk(c, depth + 1, visit, data)))
      return r;
  return 0;
}

static int print_node(const node *n, int depth, void *data) {
  FILE *out = data;
  fprintf(out, "%*s%s%s", depth * 2, "", n->name, n->kind == K_DIR ? "/" : "");
  if (n->kind == K_FILE)
    fprintf(out, " %zu", n->size);
  fputc('\n', out);
  return 0;
}

struct largest {
  const node *n;
  size_t size;
};
static int find_largest(const node *n, int depth, void *data) {
  struct largest *l = data;
  (void)depth;
  if (n->kind == K_FILE && n->size > l->size) {
    l->n = n;
    l->size = n->size;
  }
  return 0;
}

static char *full_path(const node *n) {
  size_t len = 0;
  for (const node *up = n; up && up->parent; up = up->parent)
    len += strlen(up->name) + 1;
  char *path = malloc(len + 1);
  if (!path)
    return NULL;
  path[len] = '\0';
  size_t end = len;
  for (const node *up = n; up && up->parent; up = up->parent) {
    size_t l = strlen(up->name);
    end -= l;
    memcpy(path + end, up->name, l);
    path[--end] = '/';
  }
  return path;
}

int main(void) {
  fs *f = fs_new();
  if (!f)
    return 1;
  int made = fs_mkdir(f, "usr");
  printf("%d\n", made);
  made = fs_mkdir(f, "/usr/lib");
  printf("%d %d\n", made, fs_mkdir(f, "/usr"));
  fs_mkdir(f, "/etc");
  fs_append(f, "/etc/passwd", "root:0\n", 7);
  fs_append(f, "/etc/passwd", "me:1000\n", 8);
  fs_append(f, "/usr/lib/libc.so", "0123456789012345678901234567890123456789",
            40);
  fs_append(f, "/readme", "hi", 2);
  printf("%d %d\n", fs_append(f, "/usr", "x", 1),
         fs_append(f, "/nope/x", "x", 1));
  walk(f->root, 0, print_node, stdout);
  struct largest l = {NULL, 0};
  walk(f->root, 0, find_largest, &l);
  if (l.n) {
    char *p = full_path(l.n);
    printf("largest %s %zu\n", p, l.size);
    free(p);
  }
  printf("%d %d %d\n", fs_rename(f, "/usr/lib", "/etc/lib"),
         fs_rename(f, "/etc", "/etc/lib/etc"),
         fs_rename(f, "/readme", "/etc/a"));
  printf("%d %d\n", fs_remove(f, "/etc", false), fs_remove(f, "/", true));
  walk(f->root, 0, print_node, stdout);
  node *n = lookup(f, "/etc/lib/../a");
  printf("%.*s\n", n ? (int)n->size : 0, n ? n->bytes : "");
  printf("%d %zu %zu %zu\n", fs_remove(f, "/etc", true), f->files, f->dirs,
         f->total);
  fs_free(f);
  return 0;
}

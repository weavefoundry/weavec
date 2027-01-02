// A tree of files whose nodes are taken out of their directory after a
// comparison finds them there (RFC 0043 amendments 130 to 132).
// RUN: %convert %s
// RUN: %convert --fortified %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct inode {
  char *name;
  int is_dir;
  struct inode *parent;
  struct inode **children;
  size_t nchildren, cap;
  char *data;
  size_t size;
} inode;

static inode *inode_new(const char *name, int is_dir) {
  inode *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->name = strdup(name);
  if (!n->name) {
    free(n);
    return NULL;
  }
  n->is_dir = is_dir;
  return n;
}
static void inode_free(inode *n) {
  if (!n)
    return;
  for (size_t i = 0; i < n->nchildren; i++)
    inode_free(n->children[i]);
  free(n->children);
  free(n->data);
  free(n->name);
  free(n);
}
static int add_child(inode *dir, inode *child) {
  if (dir->nchildren == dir->cap) {
    size_t cap = dir->cap ? dir->cap * 2 : 4;
    inode **grown = realloc(dir->children, cap * sizeof *grown);
    if (!grown)
      return -1;
    dir->children = grown;
    dir->cap = cap;
  }
  child->parent = dir;
  dir->children[dir->nchildren++] = child;
  return 0;
}
static inode *find_child(inode *dir, const char *name, size_t len) {
  for (size_t i = 0; i < dir->nchildren; i++)
    if (strlen(dir->children[i]->name) == len &&
        strncmp(dir->children[i]->name, name, len) == 0)
      return dir->children[i];
  return NULL;
}
static inode *resolve(inode *root, const char *path) {
  inode *at = root;
  while (*path) {
    while (*path == '/')
      path++;
    size_t len = strcspn(path, "/");
    if (len == 0)
      break;
    if (len == 2 && path[0] == '.' && path[1] == '.') {
      if (at->parent)
        at = at->parent;
    } else if (!(len == 1 && path[0] == '.')) {
      if (!at->is_dir)
        return NULL;
      at = find_child(at, path, len);
      if (!at)
        return NULL;
    }
    path += len;
  }
  return at;
}
static inode *create(inode *root, const char *dir, const char *name,
                     int is_dir) {
  inode *parent = resolve(root, dir);
  if (!parent || !parent->is_dir || find_child(parent, name, strlen(name)))
    return NULL;
  inode *n = inode_new(name, is_dir);
  if (!n)
    return NULL;
  if (add_child(parent, n) != 0) {
    inode_free(n);
    return NULL;
  }
  return n;
}
static int write_file(inode *f, const char *text) {
  size_t len = strlen(text);
  char *data = realloc(f->data, f->size + len + 1);
  if (!data)
    return -1;
  memcpy(data + f->size, text, len + 1);
  f->data = data;
  f->size += len;
  return 0;
}
static int remove_node(inode *n) {
  inode *dir = n->parent;
  if (!dir)
    return -1;
  for (size_t i = 0; i < dir->nchildren; i++) {
    if (dir->children[i] == n) {
      memmove(&dir->children[i], &dir->children[i + 1],
              (dir->nchildren - i - 1) * sizeof *dir->children);
      dir->nchildren--;
      inode_free(n);
      return 0;
    }
  }
  return -1;
}
static int move_node(inode *n, inode *to) {
  inode *from = n->parent;
  if (!from || !to->is_dir)
    return -1;
  for (size_t i = 0; i < from->nchildren; i++) {
    if (from->children[i] != n)
      continue;
    from->children[i] = from->children[--from->nchildren];
    if (add_child(to, n) == 0)
      return 0;
    inode_free(n);
    return -1;
  }
  return -1;
}
static void show(const inode *n, int depth) {
  printf("%*s%s%s", depth * 2, "", n->name, n->is_dir ? "/" : "");
  if (n->data)
    printf(" (%zu) %s", n->size, n->data);
  putchar('\n');
  for (size_t i = 0; i < n->nchildren; i++)
    show(n->children[i], depth + 1);
}
static void path_of(const inode *n, char *out, size_t size) {
  if (!n->parent) {
    snprintf(out, size, "%s", "");
    return;
  }
  path_of(n->parent, out, size);
  size_t used = strlen(out);
  snprintf(out + used, size - used, "/%s", n->name);
}
int main(void) {
  inode *root = inode_new("", 1);
  if (!root)
    return 1;
  create(root, "/", "etc", 1);
  create(root, "/", "home", 1);
  create(root, "/home", "ann", 1);
  inode *f = create(root, "/home/ann", "notes", 0);
  if (f) {
    write_file(f, "buy milk");
    write_file(f, ", eggs");
  }
  inode *h = create(root, "/etc", "hosts", 0);
  if (h)
    write_file(h, "localhost");
  show(root, 0);
  inode *etc = resolve(root, "/home/ann/../../etc");
  if (f && etc && move_node(f, etc) == 0) {
    char path[64];
    path_of(f, path, sizeof path);
    puts(path);
  }
  inode *gone = resolve(root, "etc/hosts");
  if (gone)
    remove_node(gone);
  show(root, 0);
  inode_free(root);
  return 0;
}

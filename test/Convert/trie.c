// A trie: each node owns an array of children.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ALPHABET 26

typedef struct Trie {
  struct Trie *children[ALPHABET];
  int count;
  bool terminal;
} Trie;

Trie *trie_new(void) { return calloc(1, sizeof(Trie)); }

void trie_free(Trie *node) {
  if (node == NULL)
    return;
  for (int i = 0; i < ALPHABET; i++)
    trie_free(node->children[i]);
  free(node);
}

bool trie_insert(Trie *root, const char *word) {
  Trie *node = root;
  for (const char *p = word; *p; p++) {
    int index = *p - 'a';
    if (index < 0 || index >= ALPHABET)
      return false;
    if (node->children[index] == NULL) {
      node->children[index] = trie_new();
      if (node->children[index] == NULL)
        return false;
    }
    node = node->children[index];
    node->count++;
  }
  node->terminal = true;
  return true;
}

const Trie *trie_find(const Trie *root, const char *prefix) {
  const Trie *node = root;
  while (node != NULL && *prefix != '\0') {
    int index = *prefix++ - 'a';
    if (index < 0 || index >= ALPHABET)
      return NULL;
    node = node->children[index];
  }
  return node;
}

static bool is_leaf(const Trie *node) {
  for (int i = 0; i < ALPHABET; i++)
    if (node->children[i])
      return false;
  return true;
}

// Removes `word`; returns whether `node` can be freed by its parent.
static bool trie_remove(Trie *node, const char *word) {
  if (*word == '\0') {
    node->terminal = false;
    return is_leaf(node);
  }
  int index = *word - 'a';
  if (index < 0 || index >= ALPHABET || node->children[index] == NULL)
    return false;
  if (trie_remove(node->children[index], word + 1)) {
    free(node->children[index]);
    node->children[index] = NULL;
    return !node->terminal && is_leaf(node);
  }
  return false;
}

static void trie_walk(const Trie *node, char *buffer, size_t depth,
                      size_t size) {
  if (node->terminal) {
    buffer[depth] = '\0';
    printf("%s\n", buffer);
  }
  if (depth + 1 >= size)
    return;
  for (int i = 0; i < ALPHABET; i++) {
    if (node->children[i]) {
      buffer[depth] = (char)('a' + i);
      trie_walk(node->children[i], buffer, depth + 1, size);
    }
  }
}

int main(void) {
  Trie *root = trie_new();
  if (!root)
    return 1;
  const char *words[] = {"car", "card", "care", "cat", "dog", "do", "a"};
  for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
    if (!trie_insert(root, words[i]))
      printf("cannot insert %s\n", words[i]);
  const Trie *found = trie_find(root, "car");
  printf("%d\n", found ? found->count : 0);
  trie_remove(root, "card");
  trie_remove(root, "dog");
  char buffer[32];
  trie_walk(root, buffer, 0, sizeof(buffer));
  trie_free(root);
  return 0;
}

#ifndef DOC_H
#define DOC_H

#include <stddef.h>

enum block_type {
  BLOCK_DOCUMENT,
  BLOCK_HEADING,
  BLOCK_PARAGRAPH,
  BLOCK_CODE,
  BLOCK_QUOTE,
  BLOCK_LIST,
  BLOCK_ITEM,
  BLOCK_RULE,
  BLOCK_TYPES
};

struct block {
  enum block_type type;
  int level;   /* of a heading */
  int ordered; /* of a list */
  char *text;  /* of a leaf */
  char *info;  /* the language of a code block */
  struct block *children;
  struct block *last;
  struct block *next;
};

struct link_ref {
  char *label;
  char *url;
  char *title;
};

struct doc {
  struct block *root;
  struct link_ref *refs;
  size_t nrefs;
  size_t caprefs;
};

struct block *block_new(enum block_type type);
void block_free(struct block *b);
void block_append(struct block *parent, struct block *child);

struct doc *doc_new(void);
void doc_free(struct doc *d);
int doc_add_ref(struct doc *d, const char *label, const char *url, const char *title);
const struct link_ref *doc_find_ref(const struct doc *d, const char *label);

#endif

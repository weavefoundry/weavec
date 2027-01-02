#ifndef AST_H
#define AST_H

enum node_type { NODE_EMPTY, NODE_CHAR, NODE_ANY, NODE_CLASS, NODE_BOL, NODE_EOL,
                 NODE_CAT, NODE_ALT, NODE_REPEAT, NODE_GROUP };

struct charset {
  unsigned char bits[32];
};

struct node {
  enum node_type type;
  union {
    unsigned char ch;
    struct charset *set;
    struct {
      struct node *left;
      struct node *right;
    } pair;
    struct {
      struct node *body;
      int min;
      int max; /* -1 for no limit */
    } repeat;
    struct {
      struct node *body;
      int index;
    } group;
  } u;
};

struct node *node_new(enum node_type type);
struct node *node_pair(enum node_type type, struct node *left, struct node *right);
struct node *node_repeat(struct node *body, int min, int max);
struct node *node_group(struct node *body, int index);
void node_free(struct node *n);

void charset_add(struct charset *set, unsigned char c);
void charset_add_range(struct charset *set, unsigned char from, unsigned char to);
void charset_invert(struct charset *set);
int charset_has(const struct charset *set, unsigned char c);

#endif

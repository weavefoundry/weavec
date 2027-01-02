#ifndef EXPR_H
#define EXPR_H

struct expr {
  char op;
  int value;
  struct expr *left;
  struct expr *right;
  struct expr *parent;
};

struct expr *expr_number(int value);
struct expr *expr_binary(char op, struct expr *left, struct expr *right);
void expr_free(struct expr *e);
int expr_eval(const struct expr *e);
int expr_depth(const struct expr *e);

#endif

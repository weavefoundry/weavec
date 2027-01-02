#ifndef AST_H
#define AST_H
#include <stddef.h>
#include <stdio.h>
enum node_kind { NODE_NUM, NODE_VAR, NODE_BIN, NODE_NEG, NODE_CALL, NODE_LET };
struct node {
    enum node_kind kind;
    int line;
    union {
        double number;
        char *name;
        struct {
            char op;
            struct node *left, *right;
        } bin;
        struct node *operand;
        struct {
            char *callee;
            struct node **args;
            size_t nargs;
        } call;
        struct {
            char *target;
            struct node *value;
        } let;
    } u;
};
struct node *node_num(double v, int line);
struct node *node_var(const char *s, size_t n, int line);
struct node *node_bin(char op, struct node *left, struct node *right, int line);
struct node *node_neg(struct node *operand, int line);
struct node *node_call(char *callee, struct node **args, size_t nargs, int line);
struct node *node_let(char *target, struct node *value, int line);
void node_free(struct node *n);
void node_print(const struct node *n, FILE *out);
struct node *node_fold(struct node *n);
#endif

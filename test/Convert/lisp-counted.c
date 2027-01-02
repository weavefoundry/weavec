// A small Lisp whose values are counted: environments, closures, a reader.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum { V_NIL, V_NUMBER, V_SYMBOL, V_PAIR, V_FUNCTION, V_LAMBDA } Kind;
typedef struct Value Value;
typedef struct Env Env;
typedef Value *(*Function)(Value *args);
struct Value {
  Kind kind;
  int refs;
  union {
    double number;
    char *symbol;
    struct {
      Value *head, *tail;
    } pair;
    Function function;
    struct {
      Value *params, *body;
      Env *env;
    } lambda;
  } as;
};
typedef struct Binding {
  char *name;
  Value *value;
  struct Binding *next;
} Binding;
struct Env {
  int refs;
  Env *parent;
  Binding *bindings;
};

static long live;
static Value *value_new(Kind kind) {
  Value *v = calloc(1, sizeof *v);
  if (!v)
    abort();
  v->kind = kind;
  v->refs = 1;
  live++;
  return v;
}
static void env_release(Env *e);
static Value *retain(Value *v) {
  if (v)
    v->refs++;
  return v;
}
static void release(Value *v) {
  if (!v || --v->refs > 0)
    return;
  switch (v->kind) {
  case V_SYMBOL:
    free(v->as.symbol);
    break;
  case V_PAIR:
    release(v->as.pair.head);
    release(v->as.pair.tail);
    break;
  case V_LAMBDA:
    release(v->as.lambda.params);
    release(v->as.lambda.body);
    env_release(v->as.lambda.env);
    break;
  default:
    break;
  }
  free(v);
  live--;
}
static Env *env_new(Env *parent) {
  Env *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->refs = 1;
  if (parent)
    parent->refs++;
  e->parent = parent;
  live++;
  return e;
}
static void env_release(Env *e) {
  if (!e || --e->refs > 0)
    return;
  while (e->bindings) {
    Binding *b = e->bindings;
    e->bindings = b->next;
    free(b->name);
    release(b->value);
    free(b);
  }
  env_release(e->parent);
  free(e);
  live--;
}
static void env_define(Env *e, const char *name, Value *value) {
  for (Binding *b = e->bindings; b; b = b->next)
    if (strcmp(b->name, name) == 0) {
      release(b->value);
      b->value = value;
      return;
    }
  Binding *b = calloc(1, sizeof *b);
  if (!b)
    abort();
  b->name = strdup(name);
  b->value = value;
  b->next = e->bindings;
  e->bindings = b;
}
static Value *env_find(Env *e, const char *name) {
  for (; e; e = e->parent)
    for (Binding *b = e->bindings; b; b = b->next)
      if (strcmp(b->name, name) == 0)
        return retain(b->value);
  return NULL;
}
static Value *number(double n) {
  Value *v = value_new(V_NUMBER);
  v->as.number = n;
  return v;
}
static Value *symbol(const char *s, size_t n) {
  Value *v = value_new(V_SYMBOL);
  v->as.symbol = strndup(s, n);
  return v;
}
static Value *cons(Value *head, Value *tail) {
  Value *v = value_new(V_PAIR);
  v->as.pair.head = head;
  v->as.pair.tail = tail;
  return v;
}

typedef struct {
  const char *at;
  bool failed;
} Reader;
static void skip(Reader *r) {
  while (isspace((unsigned char)*r->at))
    r->at++;
}
static Value *read_value(Reader *r);
static Value *read_list(Reader *r) {
  skip(r);
  if (*r->at == ')') {
    r->at++;
    return NULL;
  }
  if (*r->at == '\0') {
    r->failed = true;
    return NULL;
  }
  Value *head = read_value(r);
  Value *tail = read_list(r);
  return cons(head, tail);
}
static Value *read_value(Reader *r) {
  skip(r);
  if (*r->at == '(') {
    r->at++;
    return read_list(r);
  }
  if (*r->at == '\'') {
    r->at++;
    Value *quoted = read_value(r);
    return cons(symbol("quote", 5), cons(quoted, NULL));
  }
  if (isdigit((unsigned char)*r->at) ||
      (*r->at == '-' && isdigit((unsigned char)r->at[1]))) {
    char *end;
    double n = strtod(r->at, &end);
    r->at = end;
    return number(n);
  }
  size_t n = strcspn(r->at, " \t\n()'");
  if (n == 0) {
    r->failed = true;
    return NULL;
  }
  Value *v = symbol(r->at, n);
  r->at += n;
  return v;
}
static void print(const Value *v) {
  if (!v) {
    printf("()");
    return;
  }
  switch (v->kind) {
  case V_NUMBER:
    printf("%g", v->as.number);
    break;
  case V_SYMBOL:
    printf("%s", v->as.symbol);
    break;
  case V_FUNCTION:
    printf("<function>");
    break;
  case V_LAMBDA:
    printf("<lambda>");
    break;
  case V_PAIR:
    putchar('(');
    for (;;) {
      print(v->as.pair.head);
      v = v->as.pair.tail;
      if (!v)
        break;
      if (v->kind != V_PAIR) {
        printf(" . ");
        print(v);
        break;
      }
      putchar(' ');
    }
    putchar(')');
    break;
  default:
    printf("()");
  }
}
static const Value *head(const Value *v) {
  return v && v->kind == V_PAIR ? v->as.pair.head : NULL;
}
static const Value *tail(const Value *v) {
  return v && v->kind == V_PAIR ? v->as.pair.tail : NULL;
}
static double as_number(const Value *v) {
  return v && v->kind == V_NUMBER ? v->as.number : 0;
}

static Value *f_add(Value *a) {
  double s = 0;
  for (const Value *p = a; p; p = tail(p))
    s += as_number(head(p));
  return number(s);
}
static Value *f_mul(Value *a) {
  double s = 1;
  for (const Value *p = a; p; p = tail(p))
    s *= as_number(head(p));
  return number(s);
}
static Value *f_sub(Value *a) {
  return number(as_number(head(a)) - as_number(head(tail(a))));
}
static Value *f_less(Value *a) {
  return as_number(head(a)) < as_number(head(tail(a))) ? number(1) : NULL;
}
static Value *f_car(Value *a) {
  const Value *l = head(a);
  return l && l->kind == V_PAIR ? retain(l->as.pair.head) : NULL;
}
static Value *f_cdr(Value *a) {
  const Value *l = head(a);
  return l && l->kind == V_PAIR ? retain(l->as.pair.tail) : NULL;
}
static Value *f_cons(Value *a) {
  if (!a || a->kind != V_PAIR)
    return NULL;
  Value *rest = a->as.pair.tail;
  return cons(retain(a->as.pair.head),
              rest && rest->kind == V_PAIR ? retain(rest->as.pair.head) : NULL);
}
static Value *f_list(Value *a) { return retain(a); }

static bool is_symbol(const Value *v, const char *name) {
  return v && v->kind == V_SYMBOL && strcmp(v->as.symbol, name) == 0;
}
static Value *eval(const Value *v, Env *env);
static Value *eval_list(const Value *v, Env *env) {
  if (!v || v->kind != V_PAIR)
    return NULL;
  Value *first = eval(v->as.pair.head, env);
  return cons(first, eval_list(v->as.pair.tail, env));
}
static Value *apply(Value *f, Value *args) {
  if (!f)
    return NULL;
  if (f->kind == V_FUNCTION)
    return f->as.function(args);
  if (f->kind != V_LAMBDA)
    return NULL;
  Env *scope = env_new(f->as.lambda.env);
  const Value *p = f->as.lambda.params;
  Value *a = args;
  while (p && p->kind == V_PAIR && a && a->kind == V_PAIR) {
    const Value *name = p->as.pair.head;
    if (name && name->kind == V_SYMBOL)
      env_define(scope, name->as.symbol, retain(a->as.pair.head));
    p = p->as.pair.tail;
    a = a->as.pair.tail;
  }
  Value *result = NULL;
  for (const Value *b = f->as.lambda.body; b && b->kind == V_PAIR;
       b = b->as.pair.tail) {
    release(result);
    result = eval(b->as.pair.head, scope);
  }
  env_release(scope);
  return result;
}
static Value *eval(const Value *v, Env *env) {
  if (!v)
    return NULL;
  if (v->kind == V_SYMBOL)
    return env_find(env, v->as.symbol);
  if (v->kind != V_PAIR) {
    if (v->kind == V_NUMBER)
      return number(v->as.number);
    return NULL;
  }
  const Value *op = v->as.pair.head;
  const Value *rest = v->as.pair.tail;
  if (is_symbol(op, "quote")) {
    const Value *q = head(rest);
    return retain((Value *)q);
  }
  if (is_symbol(op, "if")) {
    Value *test = eval(head(rest), env);
    const bool yes = test != NULL;
    release(test);
    return eval(yes ? head(tail(rest)) : head(tail(tail(rest))), env);
  }
  if (is_symbol(op, "define")) {
    const Value *name = head(rest);
    if (name && name->kind == V_SYMBOL)
      env_define(env, name->as.symbol, eval(head(tail(rest)), env));
    return NULL;
  }
  if (is_symbol(op, "lambda")) {
    Value *f = value_new(V_LAMBDA);
    f->as.lambda.params = retain((Value *)head(rest));
    f->as.lambda.body = retain((Value *)tail(rest));
    f->as.lambda.env = env;
    env->refs++;
    return f;
  }
  Value *f = eval(op, env);
  Value *args = eval_list(rest, env);
  Value *result = apply(f, args);
  release(f);
  release(args);
  return result;
}
static void builtin(Env *e, const char *name, Function f) {
  Value *v = value_new(V_FUNCTION);
  v->as.function = f;
  env_define(e, name, v);
}

int main(void) {
  Env *global = env_new(NULL);
  builtin(global, "+", f_add);
  builtin(global, "*", f_mul);
  builtin(global, "-", f_sub);
  builtin(global, "<", f_less);
  builtin(global, "car", f_car);
  builtin(global, "cdr", f_cdr);
  builtin(global, "cons", f_cons);
  builtin(global, "list", f_list);
  Reader r = {
      "(define fact (lambda (n) (if (< n 2) 1 (* n (fact (- n 1))))))"
      "(fact 10)"
      "(define map (lambda (f l) (if l (cons (f (car l)) (map f (cdr l))) ())))"
      "(map (lambda (x) (* x x)) '(1 2 3 4))"
      "(define adder (lambda (n) (lambda (x) (+ x n))))"
      "((adder 3) 4)"
      "(list 'a 'b (cons 1 2))"
      "(define fact 3) fact",
      false};
  for (skip(&r); *r.at && !r.failed; skip(&r)) {
    Value *form = read_value(&r);
    if (!r.failed) {
      Value *result = eval(form, global);
      print(result);
      putchar('\n');
      release(result);
    }
    release(form);
  }
  // The closures that the global scope holds hold the scope.
  while (global->bindings) {
    Binding *b = global->bindings;
    global->bindings = b->next;
    free(b->name);
    release(b->value);
    free(b);
  }
  env_release(global);
  printf("%ld live\n", live);
  return live != 0;
}

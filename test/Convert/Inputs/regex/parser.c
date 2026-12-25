#include "parser.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

struct parser {
  const char *start;
  const char *p;
  int groups;
  const char *error;
};

static struct node *parse_alternatives(struct parser *ps);

static struct node *syntax_error(struct parser *ps, const char *message) {
  if (ps->error == NULL)
    ps->error = message;
  return NULL;
}

static void add_escape(struct charset *set, char c) {
  int invert = isupper((unsigned char)c);
  switch (tolower((unsigned char)c)) {
  case 'd':
    charset_add_range(set, '0', '9');
    break;
  case 'w':
    charset_add_range(set, 'a', 'z');
    charset_add_range(set, 'A', 'Z');
    charset_add_range(set, '0', '9');
    charset_add(set, '_');
    break;
  case 's':
    charset_add(set, ' ');
    charset_add_range(set, '\t', '\r');
    break;
  }
  if (invert)
    charset_invert(set);
}

static struct node *new_class(struct parser *ps) {
  struct node *n = node_new(NODE_CLASS);
  if (n == NULL)
    return syntax_error(ps, "out of memory");
  n->u.set = calloc(1, sizeof(struct charset));
  if (n->u.set == NULL) {
    node_free(n);
    return syntax_error(ps, "out of memory");
  }
  return n;
}

static struct node *parse_class(struct parser *ps) {
  int invert = 0;
  struct node *n = new_class(ps);
  if (n == NULL)
    return NULL;
  if (*ps->p == '^') {
    invert = 1;
    ps->p++;
  }
  do {
    char from = *ps->p++;
    if (from == '\0')
      goto unterminated;
    if (from == '\\') {
      from = *ps->p++;
      if (from == '\0')
        goto unterminated;
      if (strchr("dws", from)) {
        add_escape(n->u.set, from);
        continue;
      }
    }
    char to = from;
    if (ps->p[0] == '-' && ps->p[1] != ']' && ps->p[1] != '\0') {
      to = ps->p[1];
      ps->p += 2;
    }
    if ((unsigned char)to < (unsigned char)from) {
      node_free(n);
      return syntax_error(ps, "range out of order");
    }
    charset_add_range(n->u.set, (unsigned char)from, (unsigned char)to);
  } while (*ps->p != ']');
  ps->p++;
  if (invert)
    charset_invert(n->u.set);
  return n;

unterminated:
  ps->p--;
  node_free(n);
  return syntax_error(ps, "unterminated class");
}

static struct node *parse_atom(struct parser *ps) {
  struct node *n;
  char c = *ps->p++;
  switch (c) {
  case '(': {
    int index = ++ps->groups;
    n = parse_alternatives(ps);
    if (n == NULL)
      return NULL;
    if (*ps->p != ')') {
      node_free(n);
      return syntax_error(ps, "missing )");
    }
    ps->p++;
    return node_group(n, index);
  }
  case '[':
    return parse_class(ps);
  case '.':
    return node_new(NODE_ANY);
  case '^':
    return node_new(NODE_BOL);
  case '$':
    return node_new(NODE_EOL);
  case '*':
  case '+':
  case '?':
    ps->p--;
    return syntax_error(ps, "nothing to repeat");
  case '\\':
    c = *ps->p;
    if (c == '\0')
      return syntax_error(ps, "trailing backslash");
    ps->p++;
    if (strchr("dwsDWS", c)) {
      n = new_class(ps);
      if (n)
        add_escape(n->u.set, c);
      return n;
    }
    break;
  }
  n = node_new(NODE_CHAR);
  if (n)
    n->u.ch = (unsigned char)c;
  return n;
}

static int parse_count(struct parser *ps, int *min, int *max) {
  char *end;
  const char *p = ps->p + 1;
  *min = (int)strtol(p, &end, 10);
  if (end == p)
    return -1;
  *max = *min;
  p = end;
  if (*p == ',') {
    p++;
    *max = -1;
    if (isdigit((unsigned char)*p)) {
      *max = (int)strtol(p, &end, 10);
      p = end;
    }
  }
  if (*p != '}' || *min > 100 || *max > 100 || (*max >= 0 && *max < *min))
    return -1;
  ps->p = p + 1;
  return 0;
}

static struct node *parse_repeat(struct parser *ps) {
  struct node *n = parse_atom(ps);
  while (n != NULL) {
    int min, max;
    switch (*ps->p) {
    case '*':
      min = 0, max = -1;
      ps->p++;
      break;
    case '+':
      min = 1, max = -1;
      ps->p++;
      break;
    case '?':
      min = 0, max = 1;
      ps->p++;
      break;
    case '{':
      if (parse_count(ps, &min, &max) < 0) {
        node_free(n);
        return syntax_error(ps, "bad repeat count");
      }
      break;
    default:
      return n;
    }
    n = node_repeat(n, min, max);
  }
  return NULL;
}

static struct node *parse_sequence(struct parser *ps) {
  struct node *left = NULL;
  while (*ps->p != '\0' && *ps->p != '|' && *ps->p != ')') {
    struct node *right = parse_repeat(ps);
    if (right == NULL) {
      node_free(left);
      return NULL;
    }
    left = left ? node_pair(NODE_CAT, left, right) : right;
    if (left == NULL)
      return NULL;
  }
  return left ? left : node_new(NODE_EMPTY);
}

static struct node *parse_alternatives(struct parser *ps) {
  struct node *left = parse_sequence(ps);
  while (left != NULL && *ps->p == '|') {
    ps->p++;
    struct node *right = parse_sequence(ps);
    left = node_pair(NODE_ALT, left, right);
  }
  return left;
}

struct parse_result regex_parse(const char *pattern) {
  struct parser ps = {pattern, pattern, 0, NULL};
  struct parse_result result = {0};
  result.root = parse_alternatives(&ps);
  if (result.root != NULL && *ps.p != '\0') {
    node_free(result.root);
    result.root = NULL;
    syntax_error(&ps, "unmatched )");
  }
  if (result.root == NULL && ps.error == NULL)
    ps.error = "out of memory";
  result.groups = ps.groups;
  result.error = ps.error;
  result.position = (int)(ps.p - pattern);
  return result;
}

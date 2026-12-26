#include "regex.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "match.h"
#include "nfa.h"
#include "parser.h"

struct regex {
  struct program *program;
  int groups;
};

regex *regex_new(const char *pattern, struct regex_error *err) {
  struct parse_result parsed = regex_parse(pattern);
  regex *re = NULL;

  if (parsed.error) {
    snprintf(err->message, sizeof(err->message), "%s", parsed.error);
    err->position = parsed.position;
    return NULL;
  }
  re = malloc(sizeof(*re));
  if (!re)
    goto fail;
  re->groups = parsed.groups;
  re->program = nfa_compile(parsed.root, parsed.groups);
  if (!re->program)
    goto fail;
  node_free(parsed.root);
  return re;

fail:
  snprintf(err->message, sizeof(err->message), "out of memory");
  err->position = 0;
  node_free(parsed.root);
  free(re);
  return NULL;
}

void regex_free(regex *re) {
  if (re) {
    nfa_free(re->program);
    free(re);
  }
}

int regex_groups(const regex *re) { return re->groups; }

int regex_match(const regex *re, const char *text, regex_span *spans, int max) {
  int *captures;
  int found = nfa_search(re->program, text, &captures);
  if (found <= 0)
    return found;
  int n = re->groups + 1;
  if (n > max)
    n = max;
  for (int i = 0; i < n; i++) {
    spans[i].start = captures[2 * i];
    spans[i].end = captures[2 * i + 1];
  }
  free(captures);
  return n;
}

struct text {
  char *s;
  size_t length;
  size_t size;
};

static int append(struct text *t, const char *s, size_t n) {
  if (t->length + n >= t->size) {
    size_t size = (t->length + n + 1) * 2;
    char *grown = realloc(t->s, size);
    if (!grown)
      return -1;
    t->s = grown;
    t->size = size;
  }
  memcpy(t->s + t->length, s, n);
  t->length += n;
  t->s[t->length] = '\0';
  return 0;
}

char *regex_replace(const regex *re, const char *text, const char *with) {
  struct text out = {NULL, 0, 0};
  regex_span spans[10];

  for (;;) {
    int n = regex_match(re, text, spans, 10);
    if (n < 0)
      goto fail;
    if (n == 0 || *text == '\0')
      break;
    if (append(&out, text, (size_t)spans[0].start) < 0)
      goto fail;
    for (const char *w = with; *w; w++) {
      if (w[0] == '$' && w[1] >= '0' && w[1] <= '9') {
        int g = *++w - '0';
        if (g < n && spans[g].start >= 0 && spans[g].end >= 0 &&
            append(&out, text + spans[g].start, (size_t)(spans[g].end - spans[g].start)) < 0)
          goto fail;
      } else if (append(&out, w, 1) < 0) {
        goto fail;
      }
    }
    if (spans[0].end == spans[0].start) {
      if (append(&out, text + spans[0].end, 1) < 0)
        goto fail;
      text += spans[0].end + 1;
    } else {
      text += spans[0].end;
    }
  }
  if (append(&out, text, strlen(text)) < 0)
    goto fail;
  return out.s;

fail:
  free(out.s);
  return NULL;
}

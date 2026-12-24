// RFC 0043: a tokenizer that owns its tokens, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe -D__NO_CTYPE
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

enum token_kind { TOK_END, TOK_IDENT, TOK_NUMBER, TOK_PUNCT };
struct token {
  enum token_kind kind;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL text;
  int line;
};
struct tokens {
  struct token *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};

static char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL
dup_range(const char *WEAVEC_COUNTED_BY(n) s, size_t n) {
  return strndup(s, n);
}

void tokens_free(struct tokens *WEAVEC_DROPS t) {
  for (size_t i = 0; i < t->len; i++)
    free(t->data[i].text);
  free(t->data);
  t->data = NULL;
  t->len = t->cap = 0;
}

int tokens_push(struct tokens *t, struct token tok) {
  if (t->len == t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 8;
    struct token *data = realloc(t->data, cap * sizeof *data);
    if (!data) {
      free(tok.text);
      return -1;
    }
    t->data = data;
    t->cap = cap;
  }
  t->data[t->len++] = tok;
  return 0;
}

int tokenize(struct tokens *out, const char *WEAVEC_COUNTED_BY(len) src, size_t len) {
  size_t i = 0;
  int line = 1;
  while (i < len) {
    char c = src[i];
    if (c == '\n')
      line++;
    if (isspace((unsigned char)c)) {
      i++;
      continue;
    }
    size_t start = i;
    struct token tok = {.line = line};
    if (isalpha((unsigned char)c)) {
      while (i < len && isalnum((unsigned char)src[i]))
        i++;
      tok.kind = TOK_IDENT;
    } else if (isdigit((unsigned char)c)) {
      while (i < len && isdigit((unsigned char)src[i]))
        i++;
      tok.kind = TOK_NUMBER;
    } else {
      i++;
      tok.kind = TOK_PUNCT;
    }
    tok.text = dup_range(src + start, i - start);
    if (!tok.text)
      return -1;
    if (tokens_push(out, tok) != 0)
      return -1;
  }
  return 0;
}

int main(void) {
  static const char src[] = "let x = 42;\nprint(x)";
  struct tokens t = {0};
  if (tokenize(&t, src, sizeof src - 1) == 0)
    for (size_t i = 0; i < t.len; i++)
      if (t.data[i].text)
        printf("%d:%s ", t.data[i].line, t.data[i].text);
  puts("");
  tokens_free(&t);
  return 0;
}

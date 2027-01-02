#ifndef REGEX_H
#define REGEX_H

typedef struct regex regex;

struct regex_error {
  char message[64];
  int position;
};

typedef struct {
  int start;
  int end;
} regex_span;

/* Null on an error, which *err then describes. */
regex *regex_new(const char *pattern, struct regex_error *err);
void regex_free(regex *re);
int regex_groups(const regex *re);
/* How many spans it set: the match and its groups, 0 for no match. */
int regex_match(const regex *re, const char *text, regex_span *spans, int max);
/* Each match replaced; $1 to $9 name groups. The caller frees the text. */
char *regex_replace(const regex *re, const char *text, const char *with);

#endif

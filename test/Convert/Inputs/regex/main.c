#include <stdio.h>
#include <stdlib.h>

#include "regex.h"

struct test {
  const char *pattern;
  const char *text;
};

static const struct test tests[] = {
    {"abc", "xxabcxx"},
    {"a*b+", "caaabbb"},
    {"^(a|ab)(c|bcd)(d*)$", "abcd"},
    {"(\\w+)@(\\w+)\\.com", "mail bob@example.com now"},
    {"[^a-z]+", "abc123def"},
    {"x{2,3}", "axxxxb"},
    {"(a?){3}a{3}", "aaa"},
    {"colou?r", "the color"},
    {"^$", ""},
    {"(foo|bar)+baz", "foobarbaz"},
    {"\\D[\\d.]+", "v1.25"},
    {"nope", "yes"},
    {"(ab", ""},
    {"a)", ""},
    {"*a", ""},
    {"[z-a]", ""},
    {"[abc", ""},
    {"a{5,2}", ""},
    {"a\\", ""},
};

static void run(const struct test *t) {
  struct regex_error err;
  regex_span spans[8];
  regex *re = regex_new(t->pattern, &err);
  printf("/%s/ ", t->pattern);
  if (!re) {
    printf("error at %d: %s\n", err.position, err.message);
    return;
  }
  int n = regex_match(re, t->text, spans, 8);
  if (n == 0)
    printf("no match");
  for (int i = 0; i < n; i++) {
    if (spans[i].start < 0)
      printf(" %d:-", i);
    else
      printf(" %d:'%.*s'", i, spans[i].end - spans[i].start, t->text + spans[i].start);
  }
  putchar('\n');
  regex_free(re);
}

static int replace(const char *pattern, const char *text, const char *with) {
  struct regex_error err;
  regex *re = regex_new(pattern, &err);
  if (!re)
    return -1;
  char *result = regex_replace(re, text, with);
  if (result)
    printf("s/%s/%s/ (%d groups) '%s'\n", pattern, with, regex_groups(re), result);
  free(result);
  regex_free(re);
  return result ? 0 : -1;
}

int main(void) {
  for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
    run(&tests[i]);
  if (replace("(\\w+) (\\w+)", "hello world, good day", "$2 $1") < 0 ||
      replace("[aeiou]", "replacement", "<$0>") < 0 || replace("x*", "abc", "-") < 0)
    return EXIT_FAILURE;
  return EXIT_SUCCESS;
}

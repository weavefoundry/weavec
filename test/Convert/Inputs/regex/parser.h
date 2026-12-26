#ifndef PARSER_H
#define PARSER_H

#include "ast.h"

struct parse_result {
  struct node *root;
  int groups;
  const char *error; /* null if the pattern parsed */
  int position;
};

/* The caller frees result.root with node_free. */
struct parse_result regex_parse(const char *pattern);

#endif

#ifndef MATCH_H
#define MATCH_H

#include "nfa.h"

/* 1 and the captures (offsets, -1 where a group did not match) if the text
   has a match, 0 if not, -1 without memory. The caller frees *captures. */
int nfa_search(const struct program *prog, const char *text, int **captures);

#endif

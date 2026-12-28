#ifndef ELEMENTS_BORROWED_OUT_H
#define ELEMENTS_BORROWED_OUT_H
// What elements-borrowed-out.c declares for other files (RFC 0072).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct lx { const char *WEAVEC_BORROWED at; const char *plain; };
struct s { char *WEAVEC_BORROWED *WEAVEC_OWNED items; struct lx in; };
int next(const char *WEAVEC_BORROWED *word, const char *WEAVEC_KEPT_BY(word) text);
int split(char *WEAVEC_KEPT_BY(out) text, char *WEAVEC_BORROWED *WEAVEC_OWNED *out);
void eat(char **WEAVEC_OWNED v);
void eats(char *WEAVEC_BORROWED *WEAVEC_OWNED v);
extern const char *g;
int a(struct lx *l, const char *WEAVEC_KEPT_BY(l) t);
int b(struct lx *l, const char *t);
int c(struct lx *l, const char *t);
int d(const char *t);
int bad4(char *t, char *WEAVEC_BORROWED *WEAVEC_OWNED *out);
int ok4(char *WEAVEC_KEPT_BY(out) t, char *WEAVEC_BORROWED *WEAVEC_OWNED *out);
char *WEAVEC_BORROWED *WEAVEC_OWNED bad5(char *t);
char *WEAVEC_BORROWED *WEAVEC_OWNED ok5(char *t WEAVEC_LIFETIMEBOUND);
char *WEAVEC_BORROWED *WEAVEC_OWNED bad6(void);
int bad7(char *t, struct s *s);
int ok7(char *WEAVEC_KEPT_BY(s) t, struct s *s);
int b1(void);
int b3(void);
int o3(void);
int b4(void);
int b5(char *t);
int b6(char *t, struct s *s);
int o6(char *WEAVEC_KEPT_BY(s) t, struct s *s);
int b7(char *t);
char *b8(char *t);
int o7(char *t);
int o8(char *a, char *b);
int b9(char *a, char *WEAVEC_BORROWED *WEAVEC_OWNED *out);
int b10(void);
int o10(void);
#endif

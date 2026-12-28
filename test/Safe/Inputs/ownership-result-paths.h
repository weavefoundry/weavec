#pragma once
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct thing { char *WEAVEC_OWNED name; int fd; int status; };
int load(int *fd);
void thing_close(struct thing *WEAVEC_DROPS t);
int g1(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g2(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g3(struct thing WEAVEC_OWNED_IF(return >= 0) *t);
int g4(struct thing WEAVEC_OWNED_IF(return >= 0) *t);
int g5(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g6(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g7(struct thing WEAVEC_OWNED_IF(return != 0) *t);
int g8(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g11(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g12(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g13(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g14(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g15(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g16(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g17(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g18(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g19(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g20(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g21(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g22(struct thing WEAVEC_OWNED_IF(return == 0) *t);
int g23(struct thing WEAVEC_OWNED_IF(return == 0) *t, int n);
int g24(struct thing WEAVEC_OWNED_IF(return == 0) *t, int s);

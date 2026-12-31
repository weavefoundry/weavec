// RFC 0063 amendment 6: and a flag that says something else is no such flag.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct image { int w; unsigned char *WEAVEC_OWNED pixels; };
bool decode(struct image WEAVEC_OWNED_IF(return) *out, FILE *f);
const char *decode2(struct image WEAVEC_OWNED_IF(!return) *out, FILE *f);
void note(int);
bool w1(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
    if (!ok) note(1);
    if (x) note(2);
// expected-error@+1 {{returning false while 'img->pixels' may own a block, and with 'WEAVEC_OWNED_IF(return)' the caller does not look for one then [weavec-safe:owner-leak]}}
    return !ok;
}
bool w2(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
// expected-error@+1 {{'img->pixels' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    if (x) img->pixels = malloc(1);
// expected-error@+1 {{returning false while 'img->pixels' may own a block, and with 'WEAVEC_OWNED_IF(return)' the caller does not look for one then [weavec-safe:owner-leak]}}
    return ok;
}
bool w3(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
// expected-error@+1 {{'img->pixels' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    if (!ok) img->pixels = malloc(1);
    if (x) note(2);
// expected-error@+1 {{returning false while 'img->pixels' may own a block, and with 'WEAVEC_OWNED_IF(return)' the caller does not look for one then [weavec-safe:owner-leak]}}
    return ok;
}
bool w4(struct image WEAVEC_OWNED_IF(return) *img, FILE *f) {
    const char *error = decode2(img, f);
    bool ok = error != NULL;
// expected-error@+1 {{returning false while 'img->pixels' may own a block, and with 'WEAVEC_OWNED_IF(return)' the caller does not look for one then [weavec-safe:owner-leak]}}
    return ok;
}
bool w5(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = false;
// expected-error@+1 {{'img->pixels' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    if (x) ok = decode(img, f); else img->pixels = malloc(1);
// expected-error@+1 {{returning false while 'img->pixels' may own a block, and with 'WEAVEC_OWNED_IF(return)' the caller does not look for one then [weavec-safe:owner-leak]}}
    return ok;
}
void w6(FILE *f, int x) {
    struct image i;
    bool ok = decode(&i, f);
    if (!ok) note(1);
    if (x) note(2);
    if (!ok) free(i.pixels);
// expected-error@+1 {{'i.pixels' goes out of scope while it may still own its block, when 'ok' is true [weavec-safe:owner-leak]}}
}
void w7(FILE *f, int x) {
    struct image i;
    bool ok = decode(&i, f);
    if (ok) note(1);
    if (x) note(2);
// expected-error@+1 {{'i.pixels' goes out of scope while it may still own its block, when 'ok' is true [weavec-safe:owner-leak]}}
}
void k6(FILE *f, int x) {
    struct image i;
    bool ok = decode(&i, f);
    if (!ok) note(1);
    if (x) note(2);
    if (ok) free(i.pixels);
}
void w8(FILE *f, int x) {
    struct image i = {0};
    if (x) i.pixels = malloc(3);
    bool ok = decode(&i, f);
    if (ok) free(i.pixels);
// expected-error@+1 {{'i.pixels' goes out of scope while it may still own its block, when 'ok' is false [weavec-safe:owner-leak]}}
}
void w9(FILE *f, int x) {
    struct image i = {0};
    bool ok = decode(&i, f);
    if (!ok) i.pixels = malloc(4);
    if (x) note(2);
    if (ok) free(i.pixels);
// expected-error@+1 {{'i.pixels' goes out of scope while it may still own its block, when 'ok' is false [weavec-safe:owner-leak]}}
}

// RFC 0063 amendment 6: a flag that holds the result of a function that owns by
// its result says so after other tests were made.
// expected-no-diagnostics
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdio.h>
#include <weavec.h>
struct image { int w; unsigned char *WEAVEC_OWNED pixels; };
bool decode(struct image WEAVEC_OWNED_IF(return) *out, FILE *f);
void note(int);
bool a1(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
    if (!ok) note(1);
    if (x) note(2);
    return ok;
}
bool a2(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok;
    ok = decode(img, f);
    if (!ok) note(1);
    if (x) note(2);
    return ok;
}
bool a3(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok;
    ok = decode(img, f);
    if (!ok) note(1);
    if (f != stdin) note(2);
    return ok;
}
bool a4(struct image WEAVEC_OWNED_IF(return) *img, FILE *g, int x) {
    FILE *f = x ? stdin : fopen("a", "rb");
    if (f == NULL) return false;
    bool ok = decode(img, f);
    if (!ok) note(1);
    if (f != stdin) fclose(f);
    return ok;
}
bool a5(struct image WEAVEC_OWNED_IF(return) *img, FILE *g, int x) {
    FILE *f = fopen("a", "rb");
    if (f == NULL) return false;
    bool ok = decode(img, f);
    if (!ok) note(1);
    fclose(f);
    return ok;
}
bool a6(struct image WEAVEC_OWNED_IF(return) *img, FILE *g, int x) {
    FILE *f = x ? stdin : fopen("a", "rb");
    if (f == NULL) return false;
    bool ok = decode(img, f);
    if (f != stdin) fclose(f);
    return ok;
}
bool a7(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    if (f == NULL) return false;
    bool ok = decode(img, f);
    if (!ok) note(1);
    note(3);
    return ok;
}
const char *why(struct image WEAVEC_OWNED_IF(!return) *out, FILE *f);
bool c1(struct image WEAVEC_OWNED_IF(return) *img, FILE *f) {
    const char *error = why(img, f);
    bool ok = error == NULL;
    return ok;
}
int decodei(struct image WEAVEC_OWNED_IF(return) *out, FILE *f);
bool b1(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
    if (!ok) note(1);
    if (x) note(2);
    return ok;
}
int b2(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    int ok = decodei(img, f);
    if (!ok) note(1);
    if (x) note(2);
    return ok;
}
bool b3(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
    if (ok) note(1);
    if (x) note(2);
    return ok;
}
bool b4(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
    if (!ok) note(1);
    while (x--) note(2);
    return ok;
}
bool b5(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
    if (!ok) note(1);
    if (x) note(2);
    if (ok) return true;
    return false;
}
bool b6(struct image WEAVEC_OWNED_IF(return) *img, FILE *f, int x) {
    bool ok = decode(img, f);
    if (!ok) note(1);
    if (x) note(2);
    if (!ok) return false;
    return true;
}

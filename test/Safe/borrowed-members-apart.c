// RFC 0041 amendment 37: a call given a struct's address may put what one member
// holds in another only if a body that the file has does so.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct stream {
    const unsigned char *WEAVEC_BORROWED next_in;
    unsigned char *WEAVEC_BORROWED next_out;
    size_t avail_out, total;
};
int step(struct stream *s); /* 0: more, 1: end */

char *WEAVEC_OWNED text(const unsigned char *data)
{
    struct stream z = {0};
    size_t cap = 100;
    char *text = malloc(cap);
    if (!text)
        return NULL;
    z.next_in = data;
    z.next_out = (unsigned char *)text;
    z.avail_out = cap;
    while (step(&z) == 0) { /* error: 'z' points into what 'text' owned */
        char *bigger = realloc(text, 2 * cap);
        if (!bigger) {
            free(text);
            return NULL;
        }
        text = bigger;
        cap *= 2;
        z.next_out = (unsigned char *)text + z.total;
        z.avail_out = cap - z.total;
    }
    return text;
}
struct pair {
    const char *WEAVEC_BORROWED a;
    const char *WEAVEC_BORROWED b;
};
int length(const struct pair *p);
static void exchange(struct pair *p) {
    const char *t = p->a;
    p->a = p->b;
    p->b = t;
}
static void both(struct pair *p) { exchange(p); }
static void step_on(struct pair *p) { p->a++; p->b = p->b + 1; }
int mixed(char *WEAVEC_OWNED text, const char *other) {
    struct pair p = {text, other};
    both(&p);
    free(text);
    p.a = other;
// expected-error@+1 {{'p' points into what 'text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    return length(&p);
}
int apart(char *WEAVEC_OWNED text, const char *other) {
    struct pair p = {text, other};
    step_on(&p);
    free(text);
    p.a = other;
    return length(&p);
}

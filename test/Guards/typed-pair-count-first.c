// RFC 0042 §3, amendment 38: the two stores of a counted pair are one step in
// either order, whatever the compiler puts between them.
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O0 -g -fweavec-safe %s -o %t0 && %t0 | FileCheck %s
// CHECK: 15
#include <stdio.h>
#include <weavec.h>
struct in {
    const unsigned char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(avail) next;
    size_t avail;
};
static unsigned pull(struct in *s)
{
    unsigned c;

    if (s->avail == 0)
        return 0;
    c = s->next[0];
    s->avail--;
    s->next++;
    return c;
}
int main(void)
{
    static const unsigned char data[4] = {1, 2, 4, 8};
    struct in s = {data, sizeof data};
    unsigned sum = 0;

    for (int i = 0; i < 5; i++)
        sum += pull(&s);
    printf("%u\n", sum); /* 15 */
    return 0;
}

// RFC 0061 amendment 49 and RFC 0056 amendment 68: what the uses of a pointer
// say that it is not. The fixed programs compile and do what they did.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix cursor.c -- -fweavec-safe
// RUN: %weavec_cc -fweavec-safe -fsyntax-only %t/cursor.c
// RUN: grep "avail_out == 0" %t/cursor.c
// RUN: not grep "WEAVEC_OWNED next_out" %t/cursor.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix argument.c -- -fweavec-safe
// RUN: not grep "free(arg)\|free(o.key)" %t/argument.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix --bounds=likely bytes.c -- -fweavec-safe
// RUN: not grep "COUNTED_BY(n) row\|NULL_TERMINATED data" %t/bytes.c
// RUN: grep "COUNTED_BY(len) data" %t/bytes.c
// RUN: %weavec_cc -O2 -fweavec-safe %t/bytes.c -o %t/bytes && %t/bytes | FileCheck %s
// CHECK: 10
// CHECK: 7
// (`next_out` steps along the buffer.)
//--- cursor.c
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
struct stream { unsigned char *next_out; size_t avail_out; };
struct encoder { struct stream z; unsigned char *out; };

static void put(struct encoder *e, size_t len)
{
    struct stream *z = &e->z;
    while (len-- > 0) {
        if (z->avail_out == 0) {
            fwrite(e->out, 1, 4, stdout);
            z->next_out = e->out;
            z->avail_out = 4;
        }
        *z->next_out++ = 'a';
        z->avail_out--;
    }
}
static char *text(size_t n)
{
    struct stream z = {0};
    char *text = calloc(n + 1, 1);
    z.next_out = (unsigned char *)text;
    z.avail_out = n;
    return text;
}
int main(void)
{
    struct encoder e = {0};
    char *t = text(3);
    e.out = calloc(4, 1);
    put(&e, 13); free(t);
    free(e.out);
    return 0;
}
//--- argument.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct text { char *key; };
static struct text *new_text(const char *line)
{
    struct text *t = malloc(sizeof *t);
    if (t != NULL)
        t->key = strdup(line);
    return t;
}
static int parse(struct text *o, int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        char *arg = argv[i];
        if (arg[0] == '-')
            return -1;
        o->key = arg;
    }
    return 0;
}
int main(int argc, char **argv)
{
    struct text o = {0}, *t = new_text("abc");
    if (parse(&o, argc, argv) == 0 && o.key != NULL)
        puts(o.key);
    if (t != NULL)
        free(t->key);
    free(t);
    return 0;
}
//--- bytes.c
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <weavec.h>

static unsigned total(const uint8_t *row, size_t n, unsigned depth)
{
    unsigned sum = 0;

    for (size_t i = 0; i < n; i++) {
        uint16_t v = row[i];
        if (depth == 16)
            memcpy(&v, row + 2 * i, sizeof v);
        sum += v;
    }
    return sum;
}
static int handle_header(const uint8_t *data, size_t len)
{
    if (len != 7 || data[4] != 0 || data[5] != 0 || data[6] > 1)
        return -1;
    return data[0] << 8 | data[1];
}

int main(int argc, char **argv)
{
    static const uint8_t wide[8] = {1, 0, 2, 0, 3, 0, 4, 0};
    static const uint8_t header[7] = {0, 7, 0, 8, 0, 0, 1};
    (void)argv;
    if (argc == 1)
        printf("%u\n", total(wide, 4, 16));
    printf("%d\n", handle_header(header, sizeof header));
    return 0;
}

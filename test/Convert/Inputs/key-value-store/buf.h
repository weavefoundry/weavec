#ifndef BUF_H
#define BUF_H
#include <stddef.h>

/* A growable byte buffer. */
struct buf {
    char *data;
    size_t len;
    size_t cap;
};

void buf_init(struct buf *b);
int buf_reserve(struct buf *b, size_t extra);
int buf_append(struct buf *b, const void *data, size_t len);
int buf_puts(struct buf *b, const char *s);
int buf_printf(struct buf *b, const char *fmt, ...);
char *buf_detach(struct buf *b);
void buf_free(struct buf *b);

#endif

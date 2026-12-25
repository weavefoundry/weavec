#include "proto.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *name;
    enum op op;
    int args;
} ops[] = {
    { "PUT", OP_PUT, 2 }, { "GET", OP_GET, 1 }, { "DEL", OP_DEL, 1 },
    { "BEGIN", OP_BEGIN, 0 }, { "COMMIT", OP_COMMIT, 0 },
    { "ROLLBACK", OP_ROLLBACK, 0 }, { "DUMP", OP_DUMP, 0 },
};

static const char *next_word(const char **p, size_t *len)
{
    const char *s = *p;
    while (isspace((unsigned char)*s))
        s++;
    const char *start = s;
    while (*s && !isspace((unsigned char)*s))
        s++;
    *len = (size_t)(s - start);
    *p = s;
    return *len ? start : NULL;
}

int request_parse(struct request *r, const char *line)
{
    memset(r, 0, sizeof *r);
    r->op = OP_BAD;
    size_t len;
    const char *word = next_word(&line, &len);
    if (!word)
        return -1;
    int args = 0;
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; i++) {
        if (strlen(ops[i].name) == len && strncmp(ops[i].name, word, len) == 0) {
            r->op = ops[i].op;
            args = ops[i].args;
        }
    }
    if (r->op == OP_BAD)
        return -1;
    if (args >= 1) {
        word = next_word(&line, &len);
        if (!word)
            return -1;
        r->key = strndup(word, len);
        if (!r->key)
            return -1;
    }
    if (args == 2) {
        while (isspace((unsigned char)*line))
            line++;
        if (!*line) {
            request_free(r);
            return -1;
        }
        r->value = strdup(line);
        if (!r->value) {
            request_free(r);
            return -1;
        }
    }
    return 0;
}

void request_free(struct request *r)
{
    free(r->key);
    free(r->value);
    r->key = r->value = NULL;
}

char *handle_line(struct store *s, const char *line)
{
    struct request r;
    struct buf out;
    buf_init(&out);
    if (request_parse(&r, line) < 0) {
        buf_puts(&out, "ERR syntax\n");
        request_free(&r);
        return buf_detach(&out);
    }
    switch (r.op) {
    case OP_PUT: {
        int rc = store_put(s, r.key, r.value);
        buf_puts(&out, rc < 0 ? "ERR memory\n" : rc ? "NEW\n" : "OK\n");
        break;
    }
    case OP_GET: {
        const char *v = store_get(s, r.key);
        if (v)
            buf_printf(&out, "%s\n", v);
        else
            buf_puts(&out, "NONE\n");
        break;
    }
    case OP_DEL:
        buf_puts(&out, store_del(s, r.key) ? "OK\n" : "NONE\n");
        break;
    case OP_BEGIN:
        buf_puts(&out, store_begin(s) < 0 ? "ERR nested\n" : "OK\n");
        break;
    case OP_COMMIT:
        store_commit(s);
        buf_puts(&out, "OK\n");
        break;
    case OP_ROLLBACK:
        store_rollback(s);
        buf_puts(&out, "OK\n");
        break;
    case OP_DUMP:
        store_dump(s, &out);
        buf_printf(&out, "(%zu)\n", store_count(s));
        break;
    case OP_BAD:
        break;
    }
    request_free(&r);
    return buf_detach(&out);
}

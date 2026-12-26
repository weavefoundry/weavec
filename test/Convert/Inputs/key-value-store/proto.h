#ifndef PROTO_H
#define PROTO_H
#include "store.h"

enum op { OP_PUT, OP_GET, OP_DEL, OP_BEGIN, OP_COMMIT, OP_ROLLBACK, OP_DUMP, OP_BAD };

struct request {
    enum op op;
    char *key;
    char *value;
};

/* Parses one line. The request owns copies of its words. */
int request_parse(struct request *r, const char *line);
void request_free(struct request *r);

/* Runs a line against the store and returns the reply, which the caller frees. */
char *handle_line(struct store *s, const char *line);

#endif

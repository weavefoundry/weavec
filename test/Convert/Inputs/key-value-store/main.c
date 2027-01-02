#include <stdio.h>
#include <stdlib.h>
#include "proto.h"

static const char *const script[] = {
    "PUT color blue", "PUT size  10 cm", "GET color", "GET nothing", "BEGIN",
    "PUT color red", "DEL size", "PUT shape round", "DUMP", "ROLLBACK", "DUMP",
    "PUT", "NOPE x", "BEGIN", "BEGIN", "DEL color", "COMMIT", "DUMP",
};

int main(int argc, char **argv)
{
    struct store *s = store_open();
    if (!s) {
        fprintf(stderr, "%s: out of memory\n", argc > 0 ? argv[0] : "kv");
        return 1;
    }
    for (size_t i = 0; i < sizeof script / sizeof script[0]; i++) {
        char *reply = handle_line(s, script[i]);
        printf("> %s\n%s", script[i], reply ? reply : "ERR\n");
        free(reply);
    }
    for (int i = 0; i < 50; i++) {
        char line[32];
        snprintf(line, sizeof line, "PUT k%02d v%d", i, i * i);
        free(handle_line(s, line));
    }
    printf("%zu entries, k07=%s\n", store_count(s), store_get(s, "k07"));
    store_close(s);
    return 0;
}

struct slice { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) at; size_t length; };
struct words { int words[4]; struct slice in; };
struct plain { int words[4]; };
struct request { struct slice name; };
struct slice ext_result(struct words *r WEAVEC_LIFETIMEBOUND);
void ext_keep(struct words *WEAVEC_KEPT_BY(out) r, struct request *out);
const char *ext_plain(struct plain *r WEAVEC_LIFETIMEBOUND);
struct slice ext_in(struct words *r WEAVEC_LIFETIMEBOUND);

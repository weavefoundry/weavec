#include <stddef.h>
#include <weavec.h>

#define TEXT const char *WEAVEC_NULL_TERMINATED
struct view {
  const char *WEAVEC_BORROWED text;
  int n;
};
struct views {
  struct view a, b;
};
struct named {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL name;
};
extern struct view shown;
extern struct view *shown_at;
extern const char *shown_text;

int look(const struct view *v);
int sum(const struct view *WEAVEC_COUNTED_BY(n) v, int n);
int next(struct view *v);
void use(struct view v);
void init(struct view *v, const char *WEAVEC_ESCAPES text);
void sink(char *WEAVEC_OWNED block);
const char *rest(const struct view *v WEAVEC_LIFETIMEBOUND);
struct view view_of(TEXT text WEAVEC_LIFETIMEBOUND);
struct view name_of(const struct named *n WEAVEC_LIFETIMEBOUND);

struct view literal(TEXT text WEAVEC_LIFETIMEBOUND);
struct view in_local(TEXT text WEAVEC_LIFETIMEBOUND);
struct view constant(void);
struct views both(TEXT a WEAVEC_LIFETIMEBOUND, TEXT b);
struct view unsaid(TEXT text);
struct view of_local(TEXT text WEAVEC_LIFETIMEBOUND);
struct view of_owner(void);
struct view written(TEXT text WEAVEC_LIFETIMEBOUND);
struct view copied(const struct view *v);

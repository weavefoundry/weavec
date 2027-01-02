#include <stdio.h>
#include <stdlib.h>

#include "html.h"
#include "parse.h"

static const char *const samples[] = {
    "# Title with *emphasis* #\n\nA paragraph with **strong *nested* text**,\nand `code <b>`.\n",
    "- one\n- two\n  - inner a\n  - inner b\n- three\n\n1. first\n2. second\n",
    "> quoted text\n> # heading\n>\n> - item\n\n---\n\nafter\n",
    "```c\nint main(void) { return a < b && c; }\n```\n\n```\nplain\n\nblock\n```\n",
    ("See [the site][home], [home] and [here](http://x.org/?a=1&b=2).\n\n"
    "[home]: http://example.com \"The home page\"\n[unused]: /nowhere\n"),
    "Not a *rule, not [a link] nor \\*emphasis\\*.\r\nSecond line_with_underscores.\r\n",
    "",
};

int main(void) {
  int status = 0;
  for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
    struct doc *d = markdown_parse(samples[i]);
    if (!d) {
      fprintf(stderr, "sample %zu: out of memory\n", i);
      return 1;
    }
    char *html = html_render(d);
    if (!html)
      status = 1;
    else
      printf("== %zu (%zu references)\n%s", i, d->nrefs, html);
    free(html);
    doc_free(d);
  }
  return status;
}

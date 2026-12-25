#include "html.h"

#include <string.h>

#include "inline.h"
#include "strbuf.h"

struct renderer {
  const struct doc *doc;
  struct strbuf out;
  int tight;
};

typedef void (*render_fn)(struct renderer *r, const struct block *b);

static void render_block(struct renderer *r, const struct block *b);

static void render_children(struct renderer *r, const struct block *b) {
  for (const struct block *c = b->children; c; c = c->next)
    render_block(r, c);
}

static void render_text(struct renderer *r, const char *text) {
  if (text)
    render_inline(r->doc, &r->out, text, strlen(text));
}

static void render_heading(struct renderer *r, const struct block *b) {
  sb_printf(&r->out, "<h%d>", b->level);
  render_text(r, b->text);
  sb_printf(&r->out, "</h%d>\n", b->level);
}

static void render_paragraph(struct renderer *r, const struct block *b) {
  if (r->tight) {
    render_text(r, b->text);
    return;
  }
  sb_puts(&r->out, "<p>");
  render_text(r, b->text);
  sb_puts(&r->out, "</p>\n");
}

static void render_code_block(struct renderer *r, const struct block *b) {
  if (b->info)
    sb_printf(&r->out, "<pre><code class=\"language-%s\">", b->info);
  else
    sb_puts(&r->out, "<pre><code>");
  escape_html(&r->out, b->text, strlen(b->text));
  sb_puts(&r->out, "</code></pre>\n");
}

static void render_quote(struct renderer *r, const struct block *b) {
  sb_puts(&r->out, "<blockquote>\n");
  render_children(r, b);
  sb_puts(&r->out, "</blockquote>\n");
}

static void render_list(struct renderer *r, const struct block *b) {
  const char *tag = b->ordered ? "ol" : "ul";
  sb_printf(&r->out, "<%s>\n", tag);
  render_children(r, b);
  sb_printf(&r->out, "</%s>\n", tag);
}

static void render_item(struct renderer *r, const struct block *b) {
  int tight = r->tight;
  r->tight = b->children == b->last || (b->children && b->children->next == b->last &&
                                        b->last->type == BLOCK_LIST);
  sb_puts(&r->out, "<li>");
  render_children(r, b);
  sb_puts(&r->out, "</li>\n");
  r->tight = tight;
}

static void render_rule(struct renderer *r, const struct block *b) {
  (void)b;
  sb_puts(&r->out, "<hr>\n");
}

static const render_fn renderers[BLOCK_TYPES] = {
    [BLOCK_DOCUMENT] = render_children, [BLOCK_HEADING] = render_heading,
    [BLOCK_PARAGRAPH] = render_paragraph, [BLOCK_CODE] = render_code_block,
    [BLOCK_QUOTE] = render_quote, [BLOCK_LIST] = render_list,
    [BLOCK_ITEM] = render_item, [BLOCK_RULE] = render_rule,
};

static void render_block(struct renderer *r, const struct block *b) { renderers[b->type](r, b); }

char *html_render(const struct doc *d) {
  struct renderer r = {.doc = d};
  sb_init(&r.out);
  render_block(&r, d->root);
  return sb_detach(&r.out);
}

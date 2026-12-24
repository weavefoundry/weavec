import { readdir, readFile, writeFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { load } from 'cheerio';

/**
 * Keeps the RFCs from burying the guides in search. They hold most of the
 * site's words, so an RFC is indexed by its title and its summary only, and
 * its summary counts for less than a guide's text. (One that was superseded is
 * not indexed at all: prepare-content.mjs.)
 *
 * It must run before Starlight, which builds the index in the same hook.
 */
export function searchScope() {
  return {
    name: 'search-scope',
    hooks: {
      'astro:build:done': async ({ dir }) => {
        const rfcs = new URL('rfcs/', dir);
        for (const name of await readdir(rfcs)) {
          if (!/^\d{4}-/.test(name) || name.endsWith('.md')) continue;
          const file = fileURLToPath(new URL(`${name}/index.html`, rfcs));
          const html = await readFile(file, 'utf8');
          await writeFile(file, summaryOnly(html));
        }
      },
    },
  };
}

/** Marks what follows the section "Summary" as not indexed, and the rest as
 * less important. */
export function summaryOnly(html) {
  const $ = load(html);
  const summary = $('.sl-markdown-content > :has(> h2#summary)');
  summary.nextAll('.level-h2').first().nextAll().addBack().attr('data-pagefind-ignore', '');
  $('.sl-markdown-content').attr('data-pagefind-weight', '0.3');
  return $.html();
}

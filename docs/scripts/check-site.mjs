// Validate the complete output, including cross-page fragments and local assets.
import { readdir, readFile, stat } from 'node:fs/promises';
import path from 'node:path';
import { load } from 'cheerio';

const directory = path.resolve('dist');
const pages = new Map();
const errors = [];
const knownElements = new Set(
  (
    'a article aside b blockquote br button caption circle code dd defs del details div dl dt em ' +
    'fieldset figcaption figure form g h1 h2 h3 h4 h5 h6 header hr i img input kbd label legend li ' +
    'line link nav ol option p path pre rect script section select small span strong style sub summary ' +
    'sup svg table tbody td text th thead tr ul use wbr'
  ).split(' '),
);
async function crawl(folder) {
  for (const entry of await readdir(folder, { withFileTypes: true })) {
    const file = path.join(folder, entry.name);
    if (entry.isDirectory()) await crawl(file);
    else if (entry.name.endsWith('.html')) {
      const relative = path.relative(directory, file).split(path.sep).join('/');
      const url = '/' + relative.replace(/index\.html$/, '');
      pages.set(url, { file, $: load(await readFile(file, 'utf8')) });
    }
  }
}
await crawl(directory);
for (const [url, { $ }] of pages) {
  const missing = (message) => errors.push(`${url}: ${message}`);
  if ($('h1').length !== 1) missing(`expected one h1, found ${$('h1').length}`);
  if (!$('title').text().trim()) missing('missing title');
  if (!$('meta[name="description"]').attr('content')) missing('missing description');
  const canonical = $('link[rel="canonical"]').attr('href');
  if (!canonical?.startsWith('https://weavec.com/')) missing('missing canonical domain');
  if ($('a[href*=".generated"],a[href*="/src/content/"]').length)
    missing('generated source leaked into links');
  // A placeholder such as <name> outside a code span is read as an element, and
  // a line that starts with one breaks the span it is in.
  const prose = $('.sl-markdown-content').clone();
  for (const { tagName } of prose.find('*').toArray())
    if (!/-/.test(tagName) && !knownElements.has(tagName)) missing(`unknown element <${tagName}>`);
  if (prose.find('pre:not([data-language])').length) missing('a code block without highlighting');
  prose.find('pre, code, script, .not-content').remove();
  if (prose.text().includes('`')) missing('a code span did not close: a backtick is in the text');
  // Anchors that moved to another page (the `moved` frontmatter).
  const moved = JSON.parse($('#moved-anchors').text() || '{}');
  for (const [anchor, target] of Object.entries(moved)) {
    const { pathname, hash } = new URL(target, 'https://weavec.com');
    if ($(`[id="${anchor}"]`).length) missing(`anchor #${anchor} is still on the page`);
    const page = pages.get(pathname);
    if (!page || (hash && !page.$(`[id="${decodeURIComponent(hash.slice(1))}"]`).length))
      missing(`moved anchor #${anchor} leads nowhere: ${target}`);
  }
  // A line break before inline code in an .astro file can lose its space.
  for (const element of $('main code, main a').toArray())
    if (element.prev?.type === 'text' && /[a-z,]$/.test(element.prev.data))
      missing(`"${element.prev.data.trim().slice(-20)}${$(element).text()}" needs a space`);
  for (const element of $('a[href],img[src],script[src],link[href]').toArray()) {
    const attribute = ['img', 'script'].includes(element.tagName) ? 'src' : 'href';
    const raw = $(element).attr(attribute);
    if (!raw || /^(mailto:|tel:|data:|javascript:)/i.test(raw)) continue;
    const target = new URL(raw, `https://weavec.com${url}`);
    const repoPath = target.pathname.match(
      /^\/weavefoundry\/weavec\/(?:blob|edit|tree)\/main\/(.+)$/,
    );
    if (target.origin === 'https://github.com' && repoPath) {
      try {
        await stat(path.resolve('..', decodeURI(repoPath[1])));
      } catch {
        missing(`missing repository target ${raw}`);
      }
    }
    if (target.origin !== 'https://weavec.com') continue;
    const pathname = decodeURI(target.pathname);
    const targetPage = pages.get(pathname) || pages.get(pathname + '/');
    if (targetPage) {
      if (target.hash) {
        const id = decodeURIComponent(target.hash.slice(1));
        if (
          !targetPage
            .$('[id]')
            .toArray()
            .some((node) => targetPage.$(node).attr('id') === id)
        )
          missing(`missing anchor ${raw}`);
      }
    } else {
      try {
        await stat(path.join(directory, pathname));
      } catch {
        missing(`missing local target ${raw}`);
      }
    }
  }
}
for (const file of [
  'sitemap-index.xml',
  'sitemap-0.xml',
  'robots.txt',
  'social-card.png',
  'favicon.svg',
  'pagefind/pagefind.js',
  '404.html',
  'llms.txt',
  'llms-full.txt',
  'getting-started/introduction.md',
]) {
  try {
    await stat(path.join(directory, file));
  } catch {
    errors.push(`Missing required output: ${file}`);
  }
}
if (errors.length) {
  console.error(errors.join('\n'));
  throw new Error(`${errors.length} site validation errors`);
}
console.log(
  `Validated ${pages.size} HTML pages: titles, descriptions, canonical URLs, links, anchors, and assets.`,
);

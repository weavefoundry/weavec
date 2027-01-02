// Build the website from the repository's maintained Markdown, without copies to edit.
import { readFile, writeFile, readdir, mkdir, rm, rename } from 'node:fs/promises';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import GithubSlugger from 'github-slugger';
import {
  repository,
  sections,
  rewriteMarkdown,
  rfcStatus,
  highlightSessions,
  newer,
  older,
  describe,
} from './content.mjs';
import { newerRules, ruleGroups, ruleNames } from './rules.mjs';

const root = fileURLToPath(new URL('../../', import.meta.url));
const docs = path.join(root, 'docs');
const output = path.join(docs, '.generated');
const pages = [];
const routes = {};
const read = (source) => readFile(path.join(root, source), 'utf8');
const cmake = await read('CMakeLists.txt');
const version = cmake.match(/VERSION\s+(\d+\.\d+\.\d+)/)?.[1] || 'development';
const cleanTitle = (text) => text.replaceAll('`', '');

// `<!-- include <file> -->`: a Markdown file of the repository, to be read and
// copied as it is (RFC 0059 §9: what `weavec agents` prints).
async function included(markdown) {
  let out = markdown;
  for (const [marker, source] of markdown.matchAll(/^<!-- include (\S+) -->$/gm)) {
    const text = await read(source);
    out = out.replace(marker, () => '````md\n' + text.trimEnd() + '\n````');
  }
  return out;
}

async function writeChanged(destination, content) {
  const bytes = Buffer.isBuffer(content) ? content : Buffer.from(content);
  try {
    if ((await readFile(destination)).equals(bytes)) return;
  } catch (error) {
    if (error.code !== 'ENOENT') throw error;
  }
  // Keep imported files available while the dev server handles concurrent requests.
  const temporary = destination + '.tmp';
  await writeFile(temporary, bytes);
  await rename(temporary, destination);
}

function commitDate(source) {
  try {
    return (
      execFileSync('git', ['log', '-1', '--format=%cI', '--', source], {
        cwd: root,
        encoding: 'utf8',
        stdio: ['ignore', 'pipe', 'ignore'],
      }).trim() || false
    );
  } catch {
    return false; // Source archives have no Git history.
  }
}

function add(source, route, title, body, extra = {}) {
  pages.push({ source, route, title: cleanTitle(title), body, extra });
  routes[source] ??= `/${route}/`;
}

async function whole(source, route, extra = {}) {
  const markdown = await read(source);
  const title = markdown.match(/^# (.+)$/m)?.[1];
  if (!title) throw new Error(`Missing title: ${source}`);
  add(source, route, title, markdown.replace(/^# .+\n+/m, ''), extra);
}

// Makes a page of each `##` section of a source. A link to a section's anchor
// anywhere in the repository goes to its page (content.mjs, rewriteUrl).
async function split(source, routeOf, extraOf = () => ({})) {
  const markdown = await read(source);
  const parts = sections(markdown);
  for (const part of parts) {
    const route = routeOf(part);
    const extra = extraOf(part);
    routes[`${source}#${part.slug}`] = `/${route}/`;
    const slugger = new GithubSlugger();
    for (const heading of part.body.matchAll(/^#{3,6} (.+)$/gm)) {
      const slug = slugger.slug(cleanTitle(heading[1]));
      routes[`${source}#${slug}`] ??= `/${route}/#${slug}`;
    }
    // The section's own heading is the page's title, so the rest move up a level.
    const body = part.body
      .replace(/^## .+\n+/, '')
      .replace(/^```[\s\S]*?^```|^#(?=##+ )/gm, (match) => (match === '#' ? '' : match));
    add(source, route, part.title, body, extra);
  }
  const intro = markdown.slice(0, markdown.indexOf('\n## ')).replace(/^# .+\n+/, '');
  return { intro, parts };
}

await mkdir(output, { recursive: true });
const stale = new Set(
  (await readdir(output, { recursive: true })).filter((name) => /\.(md|mdx|json)$/.test(name)),
);

// Files the RFCs and the README link to, whose content is a page of the site.
routes['docs/annotations.md'] = '/reference/annotations/';
routes['docs/roadmap.md'] = '/project/roadmap/';

// RFC 0043 §12: the rules' explanations, which weavec explain prints.
const rulesSource = 'resources/safe/rules.md';
const ruleEntries = ruleGroups.flatMap((group) => group.rules);
const rules = await split(
  rulesSource,
  (part) => `reference/rules/${part.title}`,
  (part) => {
    const entry = ruleEntries.find(({ name }) => name === part.title);
    if (!entry) throw new Error(`scripts/rules.mjs does not list the rule ${part.title}`);
    // What an error prints, so that a search for it finds the rule.
    const inCxx = part.body.includes('\n### In C++\n')
      ? ` For C++, go to [In C++](/reference/rules/${part.title}/#in-c).`
      : '';
    if (!['safe-cxx', 'fix', 'defined'].includes(part.title))
      part.body = part.body.replace(
        /^(## .+\n+)/,
        `$1Its errors end in \`[weavec-safe:${part.title}]\`.${inCxx}\n\n`,
      );
    const difference = newerRules[part.title];
    if (difference)
      part.body = newer(
        part.body.replace(
          /^(## .+\n+.+\n+)/,
          `$1<!-- since 0.26.0 -->\n${difference}\n<!-- /since -->\n\n`,
        ),
        version,
      ).replaceAll('%VERSION%', version);
    return {
      lead: entry.summary,
      languages: entry.languages,
      description: entry.summary,
      keywords: [`weavec-safe:${part.title}`],
    };
  },
);
for (const name of ruleNames)
  if (!rules.parts.some((part) => part.title === name))
    throw new Error(`${rulesSource} has no section for the rule ${name}`);
// RFC 0051 §10: the list of undefined behavior (weavec explain undefined).
await whole('resources/safe/undefined.md', 'reference/undefined');

await whole('docs/development.md', 'contributing/development');
await whole('docs/releasing.md', 'contributing/releasing');
await whole('docs/rfcs/README.md', 'rfcs/process');
pages.at(-1).title = 'The RFC process';
pages.at(-1).body = pages.at(-1).body.split('## Index')[0];

const architecture = await split('docs/architecture.md', (part) => `internals/${part.slug}`);
add(
  'docs/architecture.md',
  'internals/architecture',
  'Architecture',
  architecture.intro.replace(/^###/gm, '##'),
);
routes['docs/architecture.md'] = '/internals/architecture/';
for (const part of architecture.parts)
  if (!architecture.intro.includes(`](#${part.slug})`))
    throw new Error(`docs/architecture.md: the introduction does not link ${part.title}`);

const rfcs = [];
for (const filename of (await readdir(path.join(docs, 'rfcs'))).sort()) {
  if (!/^\d{4}-/.test(filename) || filename.startsWith('0000')) continue;
  const source = `docs/rfcs/${filename}`;
  const body = await read(source);
  const status = rfcStatus(body);
  const route = `rfcs/${filename.replace(/\.md$/, '')}`;
  // A superseded design is kept to be read, and would mislead whoever searches.
  await whole(source, route, {
    rfcStatus: status,
    ...(status === 'Superseded' && { pagefind: false }),
  });
  rfcs.push({
    number: filename.slice(0, 4),
    title: cleanTitle(body.match(/^# RFC \d+: (.+)$/m)?.[1] || filename),
    status,
    href: `/${route}/`,
  });
}

// What the next version brings, while it is not out.
async function unreleased() {
  const text = await read('docs/unreleased.md');
  const next = text.match(/until version (\d+\.\d+\.\d+) is out/)[1];
  return older(version, next) ? text.replace(/<!--[\s\S]*?-->\s*/, '') + '\n' : '';
}

try {
  await whole('CHANGELOG.md', 'project/releases');
  pages.at(-1).title = 'Release notes';
  pages.at(-1).body =
    'What changed in each version. Toolchains, source archives and checksums are on [GitHub Releases](https://github.com/weavefoundry/weavec/releases); [Install](/getting-started/installation/) says how to use them.\n\n' +
    (await unreleased()) +
    pages
      .at(-1)
      .body.replaceAll('### ⚠ BREAKING CHANGES', '### Breaking changes')
      // Release Please copies commit subjects, whose options are not in code spans.
      .replace(/(?<=\s)--[a-z][\w-]*/g, '`$&`');
} catch (error) {
  if (error.code !== 'ENOENT') throw error;
  add(
    'README.md',
    'project/releases',
    'Releases',
    'Download available source releases and checksums from [GitHub Releases](https://github.com/weavefoundry/weavec/releases). See [installation](/getting-started/installation/) to build and install. Release notes are published here when the generated changelog is available.',
  );
}

async function authored(directory) {
  for (const entry of await readdir(directory, { withFileTypes: true })) {
    const file = path.join(directory, entry.name);
    if (entry.isDirectory()) await authored(file);
    else if (/\.mdx?$/.test(entry.name)) {
      const source = path.relative(root, file);
      const route = path
        .relative(path.join(docs, 'pages'), file)
        .replace(/\.mdx?$/, '')
        .replace(/\/index$/, '');
      const raw = await readFile(file, 'utf8');
      pages.push({ source, route, raw });
      routes[source] = route === 'index' ? '/' : `/${route}/`;
    }
  }
}
await authored(path.join(docs, 'pages'));
routes['README.md'] = '/getting-started/introduction/';
routes[rulesSource] = '/reference/rules/';
routes['docs/rfcs/README.md'] = '/rfcs/';
for (const section of ['process', 'when-an-rfc-is-required'])
  routes['docs/rfcs/README.md#' + section] = '/rfcs/process/';

if (new Set(pages.map((page) => page.route)).size !== pages.length)
  throw new Error('Two documentation sources have the same route.');

for (const page of pages) {
  const extension = page.source.endsWith('.mdx') ? '.mdx' : '.md';
  const destination = path.join(output, page.route + extension);
  stale.delete(path.relative(output, destination));
  await mkdir(path.dirname(destination), { recursive: true });
  let content;
  if (page.raw) {
    let raw = newer(await included(page.raw), version).replaceAll('%VERSION%', version);
    if (!/^lastUpdated:/m.test(raw))
      raw = raw.replace(/^---\n/, `---\nlastUpdated: ${commitDate(page.source)}\n`);
    if (!/^editUrl:/m.test(raw))
      raw = raw.replace(
        /^---\n/,
        `---\neditUrl: ${JSON.stringify(repository + '/edit/main/' + page.source)}\n`,
      );
    content = highlightSessions(rewriteMarkdown(raw, page.source, routes));
  } else {
    const lastUpdated = commitDate(page.source);
    const description = describe(page.body) || `${page.title}, in the WeaveC documentation.`;
    const frontmatter = {
      title: page.title,
      description,
      editUrl: `${repository}/edit/main/${page.source}`,
      lastUpdated,
      ...page.extra,
    };
    content =
      '---\n' +
      Object.entries(frontmatter)
        .map(
          ([key, value]) =>
            `${key}: ${key === 'lastUpdated' && value ? value : JSON.stringify(value)}`,
        )
        .join('\n') +
      '\n---\n\n' +
      highlightSessions(rewriteMarkdown(page.body, page.source, routes));
  }
  await writeChanged(destination, content);
}
await writeChanged(
  path.join(output, 'project.json'),
  JSON.stringify({ version, rfcs, routes }, null, 2),
);
stale.delete('project.json');
for (const filename of stale) await rm(path.join(output, filename));
console.log(`Prepared ${pages.length} pages and ${rfcs.length} RFCs for WeaveC ${version}.`);

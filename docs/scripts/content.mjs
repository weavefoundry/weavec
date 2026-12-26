// Documentation publishing helpers. Source Markdown remains authoritative.
import path from 'node:path';
import GithubSlugger from 'github-slugger';
import { unified } from 'unified';
import remarkParse from 'remark-parse';
import { visit } from 'unist-util-visit';

export const repository = 'https://github.com/weavefoundry/weavec';

export function sections(markdown) {
  const tree = unified().use(remarkParse).parse(markdown);
  const headings = tree.children.filter((node) => node.type === 'heading' && node.depth === 2);
  const slugger = new GithubSlugger();
  const titleText = (node) => {
    let text = '';
    visit(node, (child) => {
      if (child.type === 'text' || child.type === 'inlineCode') text += child.value;
    });
    return text;
  };
  return headings.map((node, index) => ({
    title: titleText(node),
    slug: slugger.slug(titleText(node)),
    body: markdown.slice(node.position.start.offset, headings[index + 1]?.position.start.offset),
  }));
}

// The status an RFC declares in its header block (`- **Status**: Superseded`).
export function rfcStatus(markdown) {
  return markdown.match(/\*\*Status\*\*:\s*(\w+)/)?.[1] || 'Draft';
}

export function rewriteUrl(url, source, routes) {
  if (!url || /^(?:[a-z][a-z\d+.-]*:|\/\/)/i.test(url) || url.startsWith('/')) return url;
  const hashIndex = url.indexOf('#');
  const fragment = hashIndex < 0 ? '' : url.slice(hashIndex);
  const local = hashIndex < 0 ? url : url.slice(0, hashIndex);
  const resolved = local
    ? path.posix.normalize(path.posix.join(path.posix.dirname(source), decodeURI(local)))
    : source;
  // A heading that became a page of its own links to that page's top.
  const promoted = fragment && routes[resolved + fragment];
  if (promoted) return promoted;
  if (routes[resolved]) return routes[resolved] + fragment;
  if (resolved.startsWith('../')) throw new Error(`Link leaves repository: ${source}: ${url}`);
  return `${repository}/blob/main/${resolved}${fragment}`;
}

// Terminal output that the sources fence as plain text, highlighted as a session.
export function highlightSessions(markdown) {
  const tree = unified().use(remarkParse).parse(markdown);
  const starts = [];
  visit(tree, 'code', (node) => {
    if (node.lang && node.lang !== 'text') return;
    if (/^\$ |^weavec:|\[weavec-safe:|: (?:error|warning|note): /m.test(node.value))
      starts.push(node.position.start.offset);
  });
  for (const start of starts.reverse())
    markdown =
      markdown.slice(0, start) +
      markdown.slice(start).replace(/^(`{3,}|~{3,})(?:text)?/, '$1session');
  return markdown;
}

// A page's description: its first paragraph as plain text, cut at a sentence
// or a word.
export function describe(markdown, limit = 160) {
  const tree = unified().use(remarkParse).parse(markdown);
  const paragraph = tree.children.find((node) => node.type === 'paragraph');
  if (!paragraph) return '';
  let text = '';
  visit(paragraph, (node) => {
    if (node.type === 'text' || node.type === 'inlineCode') text += node.value;
  });
  text = text.replace(/\s+/g, ' ').trim();
  if (text.length <= limit) return text;
  const sentence = text.slice(0, limit).match(/^.{60,}[.:;](?= )/)?.[0];
  if (sentence) return sentence.replace(/[:;]$/, '.');
  return text.slice(0, limit - 1).replace(/[\s,;:(]+\S*$/, '') + '…';
}

export function rewriteMarkdown(markdown, source, routes) {
  const tree = unified().use(remarkParse).parse(markdown);
  const replacements = [];
  visit(tree, (node) => {
    if (!['link', 'image', 'definition'].includes(node.type)) return;
    const next = rewriteUrl(node.url, source, routes);
    if (next === node.url) return;
    const start = node.position.start.offset;
    const raw = markdown.slice(start, node.position.end.offset);
    // Locate the URL after the label, rather than a matching string in its text.
    const delimiter =
      node.type === 'definition' ? raw.indexOf(']:') + 2 : raw.lastIndexOf('](') + 2;
    const offset = raw.indexOf(node.url, delimiter);
    if (offset < 0) throw new Error(`Cannot rewrite link in ${source}: ${raw}`);
    replacements.push({ start: start + offset, end: start + offset + node.url.length, text: next });
  });
  for (const item of replacements.sort((a, b) => b.start - a.start)) {
    markdown = markdown.slice(0, item.start) + item.text + markdown.slice(item.end);
  }
  return markdown;
}

/** Whether one version comes before another. */
export const older = (left, right) => {
  const [a, b] = [left, right].map((version) => version.split('.').map(Number));
  const index = a.findIndex((part, i) => part !== b[i]);
  return index >= 0 && a[index] < b[index];
};

/**
 * The site describes the main branch, and readers have a release. What is newer
 * says so until its version is out:
 *
 *     <!-- since 0.26.0 -->
 *     A paragraph about what version 0.25.0 does instead.
 *     <!-- /since -->
 *
 * On lines of their own the tags make a note. In a line they keep the text
 * between them. Once the current version is the one named, all of it goes. So a
 * note holds no heading, table or code of the page, and a tag that makes neither
 * is an error.
 */
export function newer(markdown, current) {
  const text = (part) =>
    part
      .replace(/^<!-- since ([\d.]+) -->\n([\s\S]*?)\n<!-- \/since -->\n+/gm, (_, version, note) =>
        older(current, version)
          ? `:::note[Newer than version ${current}]\n${note.trim()}\n:::\n\n`
          : '',
      )
      .replace(/<!-- since ([\d.]+) -->([^\n]*?)<!-- \/since -->/g, (_, version, words) =>
        older(current, version) ? words : '',
      );
  const checked = (part) => {
    const note = /^<!-- since [\d.]+ -->\n(?:(?!<!-- \/since)[\s\S])*?^(#|\|).*$/m.exec(part);
    const left = /<!-- \/?since\b.*?-->/.exec(text(part));
    if (note || left) {
      throw new Error(
        `Not a note of what a version does instead: ${(note ?? left)[0].slice(0, 200)}`,
      );
    }
    return text(part);
  };
  // Every other part is a fenced block, which stays as it is.
  return markdown
    .split(/(^```[\s\S]*?^```$)/m)
    .map((part, index) => (index % 2 ? part : checked(part)))
    .join('');
}

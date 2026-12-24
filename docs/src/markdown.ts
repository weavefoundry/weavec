// A page's source as plain Markdown: the copy a reader pastes and an agent reads.
import type { CollectionEntry } from 'astro:content';

type Page = CollectionEntry<'docs'>;

/** A chart's rows as a table: the numbers are what a reader of text needs. */
function chart(rows: string, caption: string): string {
  const cells = [...rows.matchAll(/name: '([^']+)'|label: '([^']+)', value: ([\d.]+)/g)];
  let name = '';
  const lines = cells.flatMap(([, row, label, value]) => {
    if (row) name = row;
    return row ? [] : [`| ${name} | ${label} | ${value}× |`];
  });
  return ['| Program | Build | Run time |', '| --- | --- | --- |', ...lines, '', caption].join(
    '\n',
  );
}

/** Drops MDX's imports and components, keeping the text they hold. */
function plain(body: string): string {
  return body
    .split(/^(```[\s\S]*?^```$)/m)
    .map((part) =>
      part.startsWith('```')
        ? part
        : part
            .replace(/^import .*$/gm, '')
            .replace(
              /^<CostChart\s+caption="([^"]*)"\s+rows=\{\[([\s\S]*?)\]\}\s*\/>$/gm,
              (_, caption, rows) => chart(rows, caption),
            )
            .replace(/^\s*<TabItem label="([^"]+)".*>$/gm, '**$1**')
            .replace(/^\s*<\/?(?:Tabs|TabItem|Steps|CardGrid)\b.*>$/gm, '')
            .replace(/^\s*<[A-Z]\w*[^>]*\/>$/gm, ''),
    )
    .join('')
    .replace(/\n{3,}/g, '\n\n')
    .trim();
}

export function pageMarkdown(page: Page, site: URL): string {
  const { title, lead, description } = page.data;
  const url = new URL(`/${page.id === 'index' ? '' : `${page.id}/`}`, site);
  return [`# ${title}`, lead ?? description ?? '', `Source: ${url}`, plain(page.body ?? '')]
    .filter(Boolean)
    .join('\n\n')
    .concat('\n');
}

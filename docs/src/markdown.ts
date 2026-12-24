// A page's source as plain Markdown: the copy a reader pastes and an agent reads.
import type { CollectionEntry } from 'astro:content';

type Page = CollectionEntry<'docs'>;

/** Drops MDX's imports and components, keeping the text they hold. */
function plain(body: string): string {
  return body
    .split(/^(```[\s\S]*?^```$)/m)
    .map((part) =>
      part.startsWith('```')
        ? part
        : part
            .replace(/^import .*$/gm, '')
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

// The guides and the reference as one file, in the sidebar's order.
import type { APIRoute } from 'astro';
import { getCollection } from 'astro:content';
import { sections } from '../../navigation.mjs';
import { pageMarkdown } from '../markdown';

type Item = { slug?: string; items?: Item[] };
const slugs = (items: Item[]): string[] =>
  items.flatMap((item) => (item.items ? slugs(item.items) : [item.slug!]));

export const GET: APIRoute = async ({ site }) => {
  const entries = new Map((await getCollection('docs')).map((page) => [page.id, page]));
  const text = sections
    .filter(({ id }) => id !== 'project')
    .flatMap(({ items }) => slugs(items as Item[]))
    .map((slug) => pageMarkdown(entries.get(slug)!, site!));
  return new Response(text.join('\n---\n\n'));
};

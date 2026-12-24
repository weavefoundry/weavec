// The site's index for language models (llmstxt.org): each page's Markdown.
import type { APIRoute } from 'astro';
import { getCollection } from 'astro:content';
import { sections } from '../../navigation.mjs';

type Item = { label: string; slug?: string; items?: Item[] };
const pages = (items: Item[]): Item[] =>
  items.flatMap((item) => (item.items ? pages(item.items) : [item]));

export const GET: APIRoute = async ({ site }) => {
  const entries = new Map((await getCollection('docs')).map((page) => [page.id, page]));
  const lines = [
    '# WeaveC',
    '',
    '> A drop-in C and C++ compiler that checks every memory access when the program runs and stops at the first bad one. Safe C and Safe C++ add rules checked when the code compiles.',
    '',
    `Every page is Markdown at its address plus \`.md\`. The guides and the reference in one file: ${new URL('/llms-full.txt', site)}`,
  ];
  for (const { label, items } of sections) {
    lines.push('', `## ${label}`, '');
    for (const { slug, label: title } of pages(items as Item[])) {
      const page = entries.get(slug!);
      if (!page) throw new Error(`navigation.mjs lists a page that does not exist: ${slug}`);
      lines.push(`- [${title}](${new URL(`/${slug}.md`, site)}): ${page.data.description}`);
    }
  }
  return new Response(lines.join('\n') + '\n');
};

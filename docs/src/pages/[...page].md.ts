import type { APIRoute, GetStaticPaths } from 'astro';
import { getCollection } from 'astro:content';
import { pageMarkdown } from '../markdown';

export const getStaticPaths = (async () => {
  const pages = await getCollection('docs', ({ id }) => id !== '404' && id !== 'index');
  return pages.map((page) => ({ params: { page: page.id }, props: { page } }));
}) satisfies GetStaticPaths;

export const GET: APIRoute = ({ props, site }) =>
  new Response(pageMarkdown(props.page, site!), {
    headers: { 'Content-Type': 'text/markdown; charset=utf-8' },
  });

// Narrows Starlight's one sidebar to the section the page is in, and keeps
// previous and next inside it.
import { defineRouteMiddleware, type StarlightRouteData } from '@astrojs/starlight/route-data';
import { sections } from '../navigation.mjs';

type Entry = StarlightRouteData['sidebar'][number];
type Link = Extract<Entry, { type: 'link' }>;

const links = (entries: Entry[]): Link[] =>
  entries.flatMap((entry) => (entry.type === 'link' ? [entry] : links(entry.entries)));

export const onRequest = defineRouteMiddleware((context) => {
  const route = context.locals.starlightRoute;
  const owner = route.id.split('/')[0];
  const byRoute = ['internals', 'project', 'rfcs', 'contributing'].includes(owner)
    ? 'project'
    : owner === 'reference'
      ? 'reference'
      : 'guides';
  const index = Math.max(
    0,
    sections.findIndex(({ id }) => id === byRoute),
  );
  const section = route.sidebar[index];
  context.locals.section = route.id === '404' || route.id === '' ? undefined : sections[index].id;
  if (section?.type !== 'group') return;
  route.sidebar = section.entries;

  const pages = links(section.entries);
  const current = pages.findIndex((entry) => entry.isCurrent);
  const { prev, next } = route.entry.data;
  if (prev === undefined) route.pagination.prev = pages[current - 1];
  if (next === undefined) route.pagination.next = current < 0 ? undefined : pages[current + 1];

  // An RFC is not listed in the sidebar; its library is the current place.
  if (current < 0 && owner === 'rfcs')
    for (const entry of pages) entry.isCurrent = entry.href === '/rfcs/';
});

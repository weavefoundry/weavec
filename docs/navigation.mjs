// The site's sections and their sidebars. A page belongs to the section whose
// sidebar lists it; the header links each section's first page.
import { readFileSync } from 'node:fs';
import { sections as headings } from './scripts/content.mjs';
import { ruleGroups } from './scripts/rules.mjs';

const page = (label, slug) => ({ label, slug });
const group = (label, items, collapsed = false) => ({ label, collapsed, items });

// Read from the working directory, docs/, since Astro bundles this module.
const architecture = headings(readFileSync('architecture.md', 'utf8')).map((part) =>
  page(part.title.replace(/ — .*/, ''), `internals/${part.slug}`),
);

export const sections = [
  {
    id: 'guides',
    label: 'Guides',
    href: '/getting-started/introduction/',
    items: [
      group('Get started', [
        page('What WeaveC is', 'getting-started/introduction'),
        page('Install', 'getting-started/installation'),
        page('Your first check', 'getting-started/first-check'),
        page('Choose a level', 'getting-started/levels'),
      ]),
      group('Guard a program', [
        page('Add it to your build', 'guides/build-integration'),
        page('Adopt it on a codebase', 'guides/adoption'),
        page('Read a report', 'guides/reports'),
        page('Test and fuzz', 'guides/testing'),
        page('Performance', 'guides/performance'),
        page('Ship a guarded program', 'guides/deploy'),
        page('Unsafe boundaries', 'guides/unsafe'),
      ]),
      group('Write Safe C', [
        page('Safe C', 'guides/safe-c'),
        page('Bounds', 'guides/safe-c/bounds'),
        page('Ownership', 'guides/safe-c/ownership'),
        page('Values of several types', 'guides/safe-c/variants'),
        page('Threads in C', 'guides/safe-c/threads'),
        page('Convert existing C', 'guides/convert-c'),
      ]),
      group('Write Safe C++', [
        page('Safe C++', 'guides/safe-cxx'),
        page('Borrows and lifetimes', 'guides/safe-cxx/borrows'),
        page('Patterns', 'guides/safe-cxx/patterns'),
        page('Threads', 'guides/safe-cxx/threads'),
        page('Coroutines', 'guides/safe-cxx/coroutines'),
        page('Convert existing C++', 'guides/convert-cxx'),
      ]),
      group('Both languages', [
        page('Fast and checked builds', 'guides/builds'),
        page('Call other libraries', 'guides/foreign-code'),
        page('Audit what is trusted', 'guides/audit'),
        page('Work with coding agents', 'guides/agents'),
      ]),
    ],
  },
  {
    id: 'reference',
    label: 'Reference',
    href: '/reference/',
    items: [
      page('Overview', 'reference'),
      group('Tools', [
        page('weavec', 'reference/weavec'),
        page('Compiler options', 'reference/cli'),
        page('Reports', 'reference/reports'),
        page('Runtime settings', 'reference/runtime'),
        page('Ledger and audit', 'reference/ledger'),
      ]),
      group('Language', [
        page('weavec.h', 'reference/annotations'),
        page('Safe C and C++ rules', 'reference/rules'),
        ...ruleGroups.map(({ label, rules }) =>
          group(
            label,
            rules.map(({ name }) => page(name, `reference/rules/${name}`)),
            true,
          ),
        ),
      ]),
      group('What is promised', [
        page('Safety guarantees', 'reference/guarantees'),
        page('The precise statement', 'reference/specification'),
        page('Undefined behavior', 'reference/undefined'),
        page('Compatibility', 'reference/compatibility'),
        page('Troubleshooting', 'reference/troubleshooting'),
      ]),
    ],
  },
  {
    id: 'project',
    label: 'Project',
    href: '/internals/architecture/',
    items: [
      group('Design', [
        page('Architecture', 'internals/architecture'),
        group('Inside WeaveC', architecture, true),
        page('RFCs', 'rfcs'),
        page('The RFC process', 'rfcs/process'),
        page('Roadmap', 'project/roadmap'),
      ]),
      group('Releases', [page('Release notes', 'project/releases')]),
      group('Contribute', [
        page('Contribute', 'contributing/overview'),
        page('Developer guide', 'contributing/development'),
        page('Website guide', 'contributing/website'),
        page('Releasing', 'contributing/releasing'),
      ]),
    ],
  },
];

// Starlight takes one sidebar: a group per section, which src/routeData.ts
// narrows to the current section's.
export const sidebar = sections.map(({ label, items }) => ({ label, items }));

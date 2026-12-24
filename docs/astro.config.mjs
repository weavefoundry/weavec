import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';
import { satteri } from '@astrojs/markdown-satteri';
import { watchContent } from './scripts/watch-content.mjs';
import { accessibleTables } from './scripts/accessible-tables.mjs';
import { sidebar } from './navigation.mjs';

export default defineConfig({
  site: 'https://weavec.com',
  trailingSlash: 'always',
  markdown: { processor: satteri({ hastPlugins: [accessibleTables] }) },
  integrations: [
    watchContent(),
    starlight({
      title: 'WeaveC',
      description:
        'Memory safety for the C and C++ you already have: a drop-in compiler that checks every memory access and stops at the first bad one.',
      favicon: '/favicon.svg',
      editLink: { baseUrl: 'https://github.com/weavefoundry/weavec/edit/main/docs/pages/' },
      lastUpdated: true,
      credits: false,
      markdown: { processedDirs: ['./.generated'] },
      customCss: [
        '@fontsource-variable/atkinson-hyperlegible-next/wght.css',
        '@fontsource-variable/atkinson-hyperlegible-next/wght-italic.css',
        '@fontsource-variable/atkinson-hyperlegible-mono/wght.css',
        './src/styles/theme.css',
        './src/styles/prose.css',
      ],
      routeMiddleware: './src/routeData.ts',
      components: {
        Footer: './src/components/Footer.astro',
        Head: './src/components/Head.astro',
        Header: './src/components/Header.astro',
        Hero: './src/components/Home.astro',
        PageTitle: './src/components/PageTitle.astro',
        Pagination: './src/components/Pagination.astro',
        Sidebar: './src/components/Sidebar.astro',
        SiteTitle: './src/components/SiteTitle.astro',
      },
      sidebar,
    }),
  ],
});

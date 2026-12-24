import { defineCollection } from 'astro:content';
import { z } from 'astro/zod';
import { glob } from 'astro/loaders';
import { docsSchema, i18nSchema } from '@astrojs/starlight/schema';
import { i18nLoader } from '@astrojs/starlight/loaders';

export const collections = {
  i18n: defineCollection({ loader: i18nLoader(), schema: i18nSchema() }),
  docs: defineCollection({
    loader: glob({ pattern: '**/*.{md,mdx}', base: './.generated' }),
    schema: docsSchema({
      extend: z.object({
        /** An RFC's status, from its header block. */
        rfcStatus: z.string().optional(),
        /** The languages a rule applies to. */
        languages: z.string().optional(),
        /** One sentence under the title. */
        lead: z.string().optional(),
        /** Words people search for that the page itself does not use. */
        keywords: z.array(z.string()).optional(),
        /** Anchors this page used to have, and where each is now. */
        moved: z.record(z.string(), z.string()).optional(),
      }),
    }),
  }),
};

---
title: Website guide
description: Run, edit and test the documentation site, and where each of its pages comes from.
lead: How to run this site on your machine, and where each page comes from.
moved:
  local-development: /contributing/website/#run-it
  where-content-lives: /contributing/website/#where-pages-come-from
  validate-changes: /contributing/website/#test-it
  github-pages-deployment: /contributing/website/#deployment
  cloudflare-dns: /contributing/website/#deployment
---

The site is in `docs/`, built with [Astro](https://astro.build/) and [Starlight](https://starlight.astro.build/). You need Node.js 24, and no compiler.

## Run it

```sh
cd docs
npm ci
npm run dev
```

Pages reload as you save them. Search only works in a production build:

```sh
npm run build
npm run preview
```

## Where pages come from

Most pages are Markdown files in `docs/pages/`, at the path of their URL. The sidebar is in `docs/navigation.mjs`.

Some pages have their source elsewhere, because the compiler or the repository uses it too:

| Pages                      | Source                                                               |
| -------------------------- | -------------------------------------------------------------------- |
| Safe C and C++ rules       | `resources/safe/rules.md`, which `weavec-cc --weavec-explain` prints |
| Undefined behavior         | `resources/safe/undefined.md`                                        |
| Inside WeaveC              | `docs/architecture.md`, one page for each section                    |
| RFCs                       | `docs/rfcs/`                                                         |
| Developer guide, Releasing | `docs/development.md`, `docs/releasing.md`                           |
| Release notes              | `CHANGELOG.md`, which is generated, under `docs/unreleased.md`       |

`npm run prepare:content` collects all of them in `docs/.generated/`. Do not edit or commit that directory.

## At the top of a page

| Field         | What it is for                                                                       |
| ------------- | ------------------------------------------------------------------------------------ |
| `title`       | The heading, and the browser's tab                                                   |
| `description` | Search engines and link previews. Say what the page answers, in about 150 characters |
| `lead`        | The sentence under the heading                                                       |
| `keywords`    | Words that people search for and the page does not use, such as `suppress`           |
| `moved`       | Old anchors, and where each one is now. Add one when you rename a heading            |

## Say what is newer than the release

The site describes `main`, and most readers have the latest release. If something you document is not in it, say what the release does instead:

```md
<!-- since 0.26.0 -->

In version 0.25.0, this is an error.
<!-- /since -->
```

This makes a note, which goes away by itself when version 0.26.0 is out. In the middle of a line, the same tags keep the words between them until then. For a rule, add an entry to `newerRules` in `docs/scripts/rules.mjs`. Then add the change to `docs/unreleased.md`, which is shown above the release notes.

## Write examples

Examples are compiled and sessions are run, so what readers see is what they get. The words after the language say what to check:

| Fence                          | Meaning                                                                                |
| ------------------------------ | -------------------------------------------------------------------------------------- |
| `c title="copy.c"`             | A file. A later block with the same title replaces it                                  |
| `diff lang="c" title="copy.c"` | An edit to that file                                                                   |
| `console run`                  | Commands, after `$`, and exactly what they print. A line of `...` stands for any lines |
| `c accepted`                   | Safe code that compiles. `cpp` works too                                               |
| `c rejected owner-leak`        | Safe code that this rule rejects                                                       |
| `c rejected … declared`        | The same, compiled with `-fweavec-safe-bounds=declared`                                |

Check a page, or all of them, with a built compiler:

```sh
python3 scripts/check-examples.py --weavec-cc ../build/dev/bin/weavec-cc pages/guides/safe-c.md
```

## How to write

- Say what the reader can do, then how, then why if they need it.
- Use short sentences and everyday words. Explain a term where it first appears.
- Show real commands and real output.
- State limits where they matter, next to the claim.
- Leave design history to the RFCs.

## Test it

```sh
npm run format:check
npm test
npm run build
npm run test:browser
```

The tests also check that the reference has every option, environment variable, kind of report and macro that the sources have. The build fails on a broken link, a missing anchor or a page without a description, and when the introduction of `docs/architecture.md` does not link each of its parts. The browser tests cover navigation, search, both themes, small screens and accessibility. They need a browser once: `npx playwright install chromium`.

If you change how code is highlighted, delete `node_modules/.astro` before you build. Astro keeps rendered pages there.

`npm run social-card` draws the picture that link previews show.

## Deployment

The `Documentation` workflow tests pull requests, and publishes `main` to GitHub Pages. You can also start it from the Actions tab.

For maintainers: the custom domain is set under **Settings → Pages**, with **GitHub Actions** as the source, so there is no `CNAME` file. The domain's `A` records point to GitHub's addresses, and `www` is a `CNAME` to `weavefoundry.github.io`. Both are unproxied, as [GitHub's instructions](https://docs.github.com/en/pages/configuring-a-custom-domain-for-your-github-pages-site/managing-a-custom-domain-for-your-github-pages-site) require.

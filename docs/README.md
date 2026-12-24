# WeaveC documentation

The public documentation site is [weavec.com](https://weavec.com), built with
Astro and Starlight and deployed by `.github/workflows/docs.yml`.

## Work on the site

Use Node.js 24 LTS (see `.nvmrc`):

```sh
cd docs
npm ci
npm run dev
```

For the production build and search preview:

```sh
npm test
npm run build
npm run preview
```

See [the website contributor guide](pages/contributing/website.md) for the
content layout, checked examples, browser tests and deployment.

Pages are in `pages/`. The build also imports the files below, the RFCs, the
rules in `resources/safe/` and the changelog into `.generated/`; do not edit or
commit that directory. [unreleased.md](unreleased.md) is the list of changes on
the main branch that no release has yet. It is shown above the release notes
until the next version is out.

## Compiler and design documentation

- [Developer guide](development.md)
- [Architecture](architecture.md)
- [Releasing](releasing.md)
- [The `weavec.h` header](pages/reference/annotations.md)
- [RFCs](rfcs/README.md)
- [Engineering roadmap](roadmap.md), and [the public one](pages/project/roadmap.md)

The existing CMake `docs` target still generates the optional Doxygen API
reference when configured with `WEAVEC_BUILD_DOCS=ON` and Doxygen is installed.

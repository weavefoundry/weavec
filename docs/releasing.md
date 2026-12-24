# Releasing

How a version of WeaveC is cut and published. Contributors do not need any of this: merge changes to `main`, and the release pull request collects them.

WeaveC publishes a source archive and self-contained toolchains to
[GitHub Releases](https://github.com/weavefoundry/weavec/releases), a
container image to `ghcr.io/weavefoundry/weavec` and a Homebrew formula.
`.github/workflows/ci.yml` calls the reusable `release.yml` workflow only
after `CI passed` succeeds on a push to `main` or a manual CI run on `main`.
PRs, merge-queue runs and forks do not publish. The release job skips a tested
commit if `main` has already advanced; the new commit must pass its own CI.

Releases are cut by merging a release pull request, so any number of pull
requests can land on `main` before one is released.
[release-please](https://github.com/googleapis/release-please) is configured
in `release-please-config.json`, with the current version in
`.release-please-manifest.json`. On every green push to `main` it opens or
updates one pull request titled `chore(release): vX.Y.Z`, which stamps the
`project(... VERSION ...)` line marked `x-release-please-version` in
`CMakeLists.txt`, the manifest, and a new `CHANGELOG.md` entry generated from
the Conventional Commits since the last release. `feat` and breaking changes
increment the minor while below 1.0, and `fix`/`perf` increment the patch;
other commit types do not open a release pull request on their own. Keep
squash-merge titles in Conventional Commit form and describe user-visible
changes in the relevant guides and commit/PR descriptions. Do not edit
`CHANGELOG.md` by hand on `main`; to adjust a release's notes, edit the
release pull request before merging it. To release a specific version, add a
`Release-As: X.Y.Z` footer to a commit on `main`.

Merging the release pull request runs CI on `main` again. When it passes,
release-please creates the `vX.Y.Z` tag on the merge commit and a draft GitHub
Release whose notes are the new changelog entry. The release job then packages
that exact tag using `git archive` and verifies the version, changelog and
required source files (`scripts/package-source.py`). Build directories and
other untracked files are excluded. The draft receives the source archive and
`SHA256SUMS` before it is made public.

RFC 0038 §6: `release.yml` then calls `.github/workflows/toolchains.yml`
for the tag. Its `build` jobs build the tag with the `release` preset and
`-DWEAVEC_VERSION_SUFFIX=` on `ubuntu-22.04` (x86-64), `ubuntu-22.04-arm`
and `macos-15`, run `ctest`, and pack `weavec-<version>-<os>-<arch>.tar.xz`.
The `smoke` jobs unpack each on clean `macos-15`, `ubuntu-22.04`,
`ubuntu-24.04` and `ubuntu-24.04-arm` runners, move it, and run
`scripts/check-toolchain.py` and `corpus-gate.py --quick --only cJSON
--only sds` with it. The `formula` job renders the formula against the
archives (`file://` URLs), installs it from a local tap on `macos-15` and
runs `brew test`. The `container` jobs build the image from
`packaging/docker/Dockerfile` on each Linux platform's own runner and run
the same checks inside it (`scripts/check-container.sh`). A pull request that changes the packaging runs
`toolchains.yml` too, with the `dev` suffix and nothing published. Then the
`publish` job uploads the archives, their checksums and the rendered
formula (`scripts/render-formula.py` from `packaging/homebrew/weavec.rb.in`)
to the draft, builds and pushes the multi-platform image to
`ghcr.io/weavefoundry/weavec`, makes the release public, and commits the
formula to `Formula/weavec.rb` in `weavefoundry/homebrew-tap`. The macOS
archive is not yet signed or notarized.

Publication needs, besides the repository's `packages: write` permission,
two things only an administrator can set up: the
`weavefoundry/homebrew-tap` repository and a `HOMEBREW_TAP_TOKEN` secret
holding a token that may push to it (without it the job warns, and the
formula must be copied from the release by hand); and, after the first
push, the `weavec` package on GitHub's registry made public (a new package
is private). A failed publication is retried by re-running the failed jobs
of the release's CI run.

Repository setup: a `RELEASE_TOKEN` secret, an organization secret shared
with the other WeaveFoundry projects, holding a fine-grained token with read
and write access to this repository's contents and pull requests (which
covers the release pull request's labels). GitHub starts no workflows for a pull request opened with
the built-in `GITHUB_TOKEN`, so without `RELEASE_TOKEN` the workflow falls
back to `GITHUB_TOKEN` and the release pull request gets no CI until it is
closed and reopened or a commit is pushed to it. The release identity needs to
be allowed to create `v*` tags under your tag rules. No PyPI, Cargo or npm
token is needed. Keep `CI passed` as the required branch-protection check.

To preview the next release, read the open release pull request. For a local
rehearsal of the packaging, run
`python scripts/package-source.py vX.Y.Z --output-dir dist` on an existing
tag, extract the archive, and follow the README's build/install instructions.
`scripts/test-release.py` checks the release-please configuration against
`CMakeLists.txt` and packages fixture tags. Release builds must configure
with `-DWEAVEC_VERSION_SUFFIX=""` to omit the development suffix.
`cpack -G TGZ` still produces a local binary installation archive; it is not
the source archive published by this workflow.

If publication fails after the tag is created, re-run the failed jobs of the
release's CI run, or manually run the **CI** workflow on `main` while its tip
is the release commit. It reruns validation, recognizes the existing tag,
reconstructs the archive, and finishes a missing or draft GitHub Release.
Already public releases are left unchanged. If `main` has advanced, recover
the existing release from a checkout of its tag using
`scripts/package-source.py` and the GitHub release UI/CLI; do not move a
published tag.

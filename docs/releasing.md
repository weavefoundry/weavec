# Releasing

How a version of WeaveC is cut and published. Contributors do not need any of this: merge changes to `main`, and the release pull request collects them.

A release is a source archive and self-contained toolchains on
[GitHub Releases](https://github.com/weavefoundry/weavec/releases), a
container image at `ghcr.io/weavefoundry/weavec`, and a Homebrew formula.

## Cut a release

1. Read the open pull request titled `chore(release): vX.Y.Z`. It is the next release: its changes to `CHANGELOG.md` are the release notes.
2. To change the notes, edit that pull request. Do not edit `CHANGELOG.md` on `main`.
3. Merge it. CI runs on `main` again, and publishes when it passes.
4. In `docs/unreleased.md`, replace the version and the text with what comes next. The site has already stopped showing them.

Any number of changes can land on `main` between releases.

## How the version is chosen

[release-please](https://github.com/googleapis/release-please) opens and updates that pull request on every green push to `main`. It reads the Conventional Commits since the last release:

| Commits since the last release           | Next version          |
| ---------------------------------------- | --------------------- |
| A `feat`, or a breaking change           | The next minor, `0.x` |
| Only `fix` and `perf`, among those       | The next patch        |
| Only other types, such as `docs` or `ci` | No release            |

It writes the version to the line of `CMakeLists.txt` marked `x-release-please-version` and to `.release-please-manifest.json`, and it is configured in `release-please-config.json`. To choose a version yourself, add a `Release-As: X.Y.Z` footer to a commit on `main`.

This works only if the titles of squashed pull requests stay Conventional Commits.

## What publishing does

`.github/workflows/ci.yml` calls `release.yml` after `CI passed` succeeds on `main`. Pull requests, merge queues and forks do not publish. If `main` has moved on since the tested commit, the job skips it, and the new commit has to pass its own CI.

1. release-please creates the tag `vX.Y.Z` and a draft GitHub Release.
2. `scripts/package-source.py` packs the tag with `git archive`, checks the version, the changelog and the required files, and adds `SHA256SUMS`.
3. `toolchains.yml` builds, tests and packs the toolchains, on the oldest system each one supports: `ubuntu-22.04`, `ubuntu-22.04-arm` and `macos-15`.
4. Smoke tests unpack each toolchain on clean machines, move it, and run `scripts/check-toolchain.py` and two projects of the corpus with it. Others install the Homebrew formula from the archives, and check the container image on each platform.
5. The `publish` job uploads the archives and the formula, pushes the image, makes the release public, and commits the formula to `weavefoundry/homebrew-tap`.

The macOS toolchain is not signed or notarized yet.

A pull request that changes the packaging runs `toolchains.yml` too, and publishes nothing.

## If publishing fails

Run the failed jobs of the release's CI run again. Or start the **CI** workflow on `main` by hand, while the release commit is still its tip. It finds the tag, builds the archives again, and finishes the draft release. A release that is already public is left alone.

If `main` has moved on, work from a checkout of the tag, with `scripts/package-source.py` and GitHub's release page. Never move a published tag.

## Rehearse one

```sh
python scripts/package-source.py vX.Y.Z --output-dir dist   # an existing tag
python scripts/test-release.py
```

The first packs a source archive, which you can unpack and [build](https://weavec.com/getting-started/installation/#build-from-source). The second checks the configuration of release-please against `CMakeLists.txt`, and packs test tags.

A release build is configured with `-DWEAVEC_VERSION_SUFFIX=""`, which leaves out the `-dev` suffix. `cpack` in a build directory packs that build. It is not the source archive.

## Setting up the repository

An administrator does these once:

| What                                   | Why                                                                                                                                                                                                                        |
| -------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| The secret `RELEASE_TOKEN`             | A fine-grained token that can write contents and pull requests here. GitHub starts no workflow for a pull request opened with its own token, so without this one, the release pull request gets no CI until it is reopened |
| The secret `HOMEBREW_TAP_TOKEN`        | A token that can push to `weavefoundry/homebrew-tap`. Without it the job warns, and you copy the formula from the release by hand                                                                                          |
| The `weavec` package made public       | GitHub's registry makes a new package private                                                                                                                                                                              |
| Tag rules that let the token make `v*` | release-please creates the tag                                                                                                                                                                                             |
| `CI passed` as the required check      | Nothing merges, or is published, without it                                                                                                                                                                                |

No token for PyPI, Cargo or npm is needed.

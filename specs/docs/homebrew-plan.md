# Homebrew distribution plan

Plan for letting Mac users install `specs` with Homebrew. This is a design document only; it does not ship a tap or change CI by itself.

## Goals

* Install via `brew` without meeting [homebrew/core](https://github.com/Homebrew/homebrew-core) / [homebrew/cask](https://github.com/Homebrew/homebrew-cask) notability bars.
* Ship a **Python-enabled** binary (bundled runtime), matching the existing GitHub macOS release story.
* Keep the current `/usr/local` `.pkg` for people who download from the [releases page](https://github.com/yoavnir/specs2016/releases).
* Do **not** install `specs-guidebook.pdf` under `share/doc` (or anywhere else on disk). Guidebook discovery is [issue #637](https://github.com/yoavnir/specs2016/issues/637): `specs @guidebook-url`.

## Non-goals

* Submitting to the main Homebrew taps.
* A source **formula** that `depends_on "python@3.x"` (workable, but not the chosen path).
* Building the guidebook PDF inside the Homebrew packaging step.

## Chosen approach

| Piece | Choice |
| --- | --- |
| Distribution | External tap + **cask** |
| Tap repo (default) | `yoavnir/homebrew-specs` |
| Cask token (default) | `specs` |
| User install | `brew install yoavnir/specs/specs` (after tap, or in one shot) |
| Homebrew artifact | Relocatable **`.tar.gz`** from the GitHub macOS release job |
| Manual artifact | Existing `.pkg` (unchanged role) |
| Guidebook | Release asset + `@guidebook-url` (#637), not packaged |

### Why cask, not formula

A formula with Homebrew’s `python@3.12` would work, but release builds already bundle Python so the binary is self-contained. A cask that installs that same kind of artifact keeps one runtime story for Mac.

### Why a relocatable tarball, not a second `.pkg`

Homebrew’s prefix is `$(brew --prefix)`: typically `/opt/homebrew` on Apple Silicon and `/usr/local` on many Intel setups. A second `.pkg` with a hardcoded prefix is wrong for a large share of users. A prefix-relative archive, staged by the cask and linked into `HOMEBREW_PREFIX`, is one artifact for both.

The legacy stub [`Formula/specs.rb`](../../Formula/specs.rb) (source build, `--python no`) is obsolete under this plan and should be removed or clearly marked when implementation starts.

## Homebrew release artifact

### Name

Something like `specs-<version>-macos.tar.gz` (exact name fixed when CI is written), attached to the same GitHub release as today’s `.pkg`.

### Layout (relative paths)

Reuse the macOS job’s binary + bundled Python work from [`.github/workflows/release.yml`](../../.github/workflows/release.yml), then pack a tree along these lines:

```text
bin/specs
bin/specs-autocomplete
lib/specs/python/...          # libpython + stdlib (as in the .pkg payload)
share/man/man1/specs.1.gz
share/zsh/site-functions/_specs
# and/or bash completion under a conventional share/ path
```

Omit the guidebook PDF. Licenses may still live under `share/doc/specs/` if useful; that is not a substitute for the PDF.

### Relocatability requirement

Today’s `.pkg` rewrites the Mach-O libpython reference to an absolute path under `/usr/local/lib/specs/python`. That is fine for the `.pkg`, but **not** for a brew-prefix-agnostic tarball.

For the Homebrew artifact, libpython (and `PYTHON_STDLIB_PATH` / home used at runtime) must resolve relative to the installed layout—e.g. `@loader_path`-style dylib references and a Python home derived from the binary location—so the same archive works under both `/opt/homebrew` and `/usr/local` after the cask stages it. Implementation should treat this as part of the packaging step, not as “reuse the `.pkg` root unchanged.”

Ad-hoc `codesign` after `install_name_tool` remains necessary on Apple Silicon, as in the current pkg job.

## Cask (in the tap)

Described here; the Ruby file lives in `homebrew-specs`, not in this repo.

* Pin `version`, `url` (release download of the tarball), and `sha256`.
* Stage the archive and link CLI entry points into `#{HOMEBREW_PREFIX}/bin` (and place manpage / completions in the usual Homebrew locations for casks).
* Caveats may mention `specs @guidebook-url` for the PDF. Quarantine/`xattr` notes matter more for the unsigned `.pkg` than for a tarball consumed by brew; add only if still needed.

Illustrative (not final) shape:

```ruby
cask "specs" do
  version "1.2.0"
  sha256 "..."

  url "https://github.com/yoavnir/specs2016/releases/download/v#{version}/specs-#{version}-macos.tar.gz"
  name "specs"
  desc "Command-line utility for parsing and re-arranging text input"
  homepage "https://github.com/yoavnir/specs2016"

  # binary / artifact stanzas as appropriate for the chosen archive layout

  caveats <<~EOS
    The guidebook PDF is not installed by this cask. Print its URL with:
      specs @guidebook-url
  EOS
end
```

## Guidebook (#637)

* CI continues to build `specs-guidebook.pdf` on Linux and attach it to the release (unchanged).
* Installed Mac binaries (`.pkg` and Homebrew tarball) should expose a configured literal such as `@guidebook-url` pointing at
  `https://github.com/yoavnir/specs2016/releases/download/v<version>/specs-guidebook.pdf`.
* That depends on [issue #637](https://github.com/yoavnir/specs2016/issues/637) (`--buildinfo` / release metadata). The macOS release job already sets `SPECS_BUILD_*`; #637 extends that into a stable guidebook URL. Treat #637 as a prerequisite or parallel track so brew users are not left without a documented way to find the PDF.

## Per-release flow

```text
GitHub release published
        |
        v
  build-macos (binary + bundled Python)
        |
        +---> existing .pkg  --> release asset (manual install)
        |
        +---> Homebrew .tar.gz --> release asset
                    |
                    v
            bump cask in yoavnir/homebrew-specs
            (version, url, sha256)
                    |
                    v
            brew update && brew upgrade
```

Until the tap cask is bumped, `brew upgrade` still serves the previous version even though the GitHub release exists.

**Recommended automation:** after the tarball is on the release, a job in `release.yml` (PAT or GitHub App with access to the tap repo) updates the cask and pushes or opens a PR. Manual fallback: download the asset, `shasum -a 256`, edit the cask, push.

The guidebook asset does not require a cask edit if `@guidebook-url` is versioned from build metadata.

## Implementation touchpoints (later)

When executing this plan (separate work):

1. **Packaging** — Add a Homebrew tarball step beside the existing macOS `.pkg` logic (likely [`.github/workflows/release.yml`](../../.github/workflows/release.yml) and helpers under [`.github/packaging/`](../../.github/packaging/)); ensure relative libpython / Python home.
2. **Publish** — Upload the tarball as a release asset next to the `.pkg`.
3. **Tap** — Create `yoavnir/homebrew-specs` with the cask; wire automated bumps.
4. **#637** — Ship `@guidebook-url` (and build-info) so caveats are honest.
5. **Docs / README** — Replace the placeholder Homebrew blurb in [`README.md`](../../README.md) with real tap install instructions; retire or gut [`Formula/specs.rb`](../../Formula/specs.rb).
6. **Smoke test** — On Apple Silicon and (if practical) Intel: install from the tap, run `@version` / a small Python-using spec, `man specs`, and `@guidebook-url`.

## Out of scope for “plan done”

This document is complete when checked into `specs/docs`. Creating the tap, changing CI, and implementing #637 are follow-on tasks.

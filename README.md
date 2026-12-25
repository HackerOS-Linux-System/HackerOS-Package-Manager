# HPM — Hacker Package Manager

HPM is the community package manager for HackerOS. It installs, builds, sandboxes,
and manages packages entirely in **your own home directory** — no root required
for day-to-day use.

## Libraries from bit.io

- **Colors** come from [`colors`](https://github.com/bit-io/colors) (`NO_COLOR`,
  `TERM=dumb` and `COLORS_LEVEL` are honoured).
- **Wren hooks** run on [`mwren`](https://github.com/bit-io/mwren); hpm only
  provides the `Hpm` API and the sandbox checks.
- **Single-file entry repositories** are created and read with
  [`git`](https://github.com/bit-io/git), so those entries need no `git` program.
  Real package repositories still use the `git` program: the library has no
  network transport and uses its own object format.

The published `mwren` lacks `native/wren`, so `bit install` reports that its
native build failed. This is expected: `bit build` then runs
`scripts/prepare-mwren.sh`, which fetches Wren 0.4.0 at a pinned commit, applies
`patches/wren-0.4.0-mwren-limits.patch` and builds it (needs network once).

## What's new in 1.1

- **Edition 2027.** All sources are `using: 2027`.
- **No C files, no `third_party/`.** libarchive and the Wren host are written in
  H# `extern` blocks; `scripts/prepare-mwren.sh` fetches Wren 0.4.0 at a pinned commit.
- **Recipes** replace `hacker unpack` / `hacker pack`: see [Recipes](#recipes).
- squashfs compression now uses the optional system tools.

## Earlier changes

- **Hooks are Wren-only.** `hooks/<name>.wren` is the single supported hook
  format — shell, Ruby, Python and Hacker Lang hooks are gone on purpose (a
  package that ships one is rejected with a clear error, never silently
  skipped). The Wren VM is embedded in hpm, so hooks need no interpreter on the
  user's machine. See [Hooks](#hooks).
- `satisfies("2.0.0", "=2.0.0")` now works (the `=` operator was documented but
  not implemented).

## What's new in 0.9

- **No more root.** Packages install to `~/.hackeros/hpm/store/`, wrappers to
  `~/.local/bin/`, desktop/icon integration to `~/.local/share/...`. Old versions
  used `/usr/lib/HackerOS/hpm/store/` + `/usr/bin/`, which required `sudo` for
  every operation. That's gone — see [Directory layout](#directory-layout).
- **`hpm dev <path>`** — test a local package directory that isn't (yet) in
  `repo-list.json` / `repo.json`. See [Local package testing](#local-package-testing-hpm-dev).
- **`hpm install <pkg> --release`** — install from a package's GitHub Release
  `.hpm` asset instead of `git clone`-ing the whole repo. See
  [Distributing via GitHub Releases](#distributing-via-github-releases---release).
- **Hooks now run sandboxed** (namespaces + seccomp + Landlock + rlimits), and
  `pre-remove` / `post-remove` / `post-update` hooks actually fire now (they
  used to be defined but never called).
- **Preflight conflict checking** — `hpm install a b c` resolves and cross-checks
  every package's manifest *before* touching any files, instead of discovering a
  conflict halfway through a multi-package install.
- **`hpm build`** can now sign packages (`--sign <key-id>`, GPG detached
  signature) and always emits a `.sha256` checksum alongside the `.hpm` archive —
  the same integrity story as pacman's `.pkg.tar.zst` + `.sig`.

## Install

```sh
hpm install <package>[@<version>]
hpm install <package> --release      # from GitHub Releases instead of git clone
hpm install @<tag>                   # install every package with a given group tag
```

No `sudo` needed. If you see a permission error, it almost always means
`~/.hackeros` or `~/.local/bin` was previously created by root (e.g. a stray
`sudo hpm ...` before 0.9) — `hpm` will tell you exactly what to `chown`.

## Commands

### Package management
| Command | Description |
|---|---|
| `hpm install <pkg>[@<ver>]...` | Install one or more packages |
| `hpm install <pkg> --release` | Install from a GitHub Release `.hpm` asset |
| `hpm install @<tag>` | Install every package tagged `<tag>` |
| `hpm remove <pkg>[@<ver>]` | Remove a package (runs pre/post-remove hooks) |
| `hpm autoremove` | Remove orphaned dependencies |
| `hpm update` | Update all packages (runs post-update hooks) |
| `hpm switch <pkg> <ver>` | Switch the active version |
| `hpm rollback [<pkg>]` | Restore previous state |
| `hpm pin` / `hpm unpin` | Lock a package to a version across updates |

### Query
| Command | Description |
|---|---|
| `hpm search <query\|@tag>` | Search the package index |
| `hpm info <package>` | Show package details |
| `hpm list` | List installed packages |
| `hpm outdated` | Show packages with available updates |
| `hpm deps <pkg>[@<ver>]` | Show dependency tree |
| `hpm diff <pkg> <v1> [<v2>]` | Compare two package versions |

### Running & building
| Command | Description |
|---|---|
| `hpm run <pkg> <bin> [args]` | Run an installed binary, sandboxed |
| `hpm build [name]` | Package the current directory into a `.hpm` archive |
| `hpm build --output <path>` | Custom output path |
| `hpm build --sign <key-id>` | Also produce a detached GPG `.sig` |
| `hpm verify <package>` | Verify SHA-256 + GPG signature |
| `hpm dev <path>` | Test a local package directory (see below) |
| `hpm dev <path> run <bin> [args]` | ...and run one of its binaries |

### Maintenance
| Command | Description |
|---|---|
| `hpm doctor` | Diagnose consistency issues |
| `hpm repair` | Auto-fix issues found by `doctor` |
| `hpm clean [--all]` | Remove cached repos/temp files (and old versions with `--all`) |
| `hpm lock <subcmd>` | Manage `hpm.lock` for reproducible installs |

Run `hpm --help` for the full, current list — this table is a summary, the
`--help` output is generated from the same code that implements the commands
so it can't drift out of sync the way this file can.

## Directory layout

```
~/.hackeros/hpm/
├── store/     installed packages (was /usr/lib/HackerOS/hpm/store/)
├── cache/     repo index (repo-list.json/repo.json) + downloaded .hpm files
└── db/        state.json, wrapper-names.json, system.lock

~/.local/
├── bin/                       binary wrappers (was /usr/bin/)
├── share/applications/        .desktop files (was /usr/share/applications/)
├── share/icons/hicolor/       icons (was /usr/share/icons/hicolor/)
├── share/pixmaps/
├── share/bash-completion/completions/
├── share/zsh/site-functions/
└── config/fish/completions/
```

Everything above is per-user. Two packages installed by two different users on
the same machine don't conflict, and nothing here needs elevated privileges.

The one exception is `hpm upgrade` (upgrading **hpm itself**, not a package it
manages) — that still touches the system-wide `hpm` binary and may ask for
`sudo`, same as upgrading any other system tool.

## Local package testing: `hpm dev`

`hpm dev` has two modes. With no path, it runs hpm's own internal test suite
(`hpm dev test` / `hpm dev test-full` / `hpm dev check-env`) — useful if you're
hacking on hpm itself.

With a path, it tests **your** package:

```sh
hpm dev ./my-package
hpm dev /home/user/packages/firefox
```

The directory needs the same layout a real package would (`info.hk`, plus
`contents/` or a build step) — it does **not** need to be listed in
`repo-list.json` / `repo.json`. This is the intended workflow for porting a new
tool: build the package directory, `hpm dev` it repeatedly while iterating, and
only register it in the repo index once it works.

`hpm dev <path>` will:
1. Load and print the manifest (name, version, arch, sandbox policy, hooks).
2. Validate hooks and check architecture compatibility.
3. Build `contents/` if it's missing (`build.toml` first, then classic
   `[build] commands` / `build.info` — same code path `hpm install` uses).
4. Run `pre-install` and `post-install` hooks, sandboxed, exactly like a real
   install (without touching `~/.hackeros/hpm/store`).
5. List every declared binary and whether it was actually found.

Then run one of its binaries through the exact same sandbox `hpm run` uses:

```sh
hpm dev ./my-package run my-binary --some-flag
```

## Directory entries (monorepo)

An entry in `repo.json` (or any index given by `HPM_REPO_JSON_URL`) can point to
a whole repository or to a directory inside one:

```json
{ "packages": {
  "my-tool": "https://github.com/someone/my-tool",
  "wren":    "https://github.com/HackerOS-Linux-System/packaging/tree/main/wren"
} }
```

Supported forms: GitHub `/tree/<branch>/<dir>`, GitLab `/-/tree/<branch>/<dir>`,
Gitea/Forgejo `/src/branch/<branch>/<dir>`. Branch names containing `/` are not
supported. `info.hk`, `build.toml`, `hooks/` and `contents/` live in `<dir>`.

Versions: the version in `info.hk` at the branch tip is always installable.
Older versions need a per-package tag (`wren-v1.2.0` or `wren/v1.2.0`);
repository-wide tags such as `v1.2.0` are ignored for directory entries.
With `--release`, the asset must be `<pkg>.hpm` or `<pkg>-<version>...hpm`.

### Single-file entries

An index entry can also point to one manifest file (`https` only, `.hk`):

```json
"my-tool":  "https://github.com/o/r/blob/main/tools/my-tool/info.hk",
"my-other": "https://example.com/pkgs/my-other.hk#sha256=<64 hex>"
```

hpm downloads just that file (max 256 KiB). It must have `[metadata]` and
`[recipe]`, because there is no `contents/` or `hooks/` next to it. Only the
current version is available. `#sha256=` pins the file; without it, changes to
the file are picked up on the next `install` or `update`. `--release` does not
apply.

## Distributing via GitHub Releases (`--release`)

`repo-list.json` / `repo.json` still just contains a repo URL — that format is
unchanged:

```json
{ "packages": { "my-tool": "https://github.com/someone/my-tool" } }
```

By default `hpm install my-tool` clones that repo with git. If you instead run

```sh
hpm build --output my-tool.hpm --sign <your-gpg-key-id>
```

in your package directory and attach `my-tool.hpm` (+ the `.sha256` it
produces, + the `.sig` if you signed it) to a GitHub Release, then anyone can
fetch that exact artifact instead of cloning your repo:

```sh
hpm install my-tool --release          # latest release
hpm install my-tool@v1.2.0 --release   # specific tag
```

hpm verifies the `.sha256` automatically if it's present next to the `.hpm`
asset. This doesn't change how packages are registered — it's purely a faster,
optionally-signed transport for packages that opt in by publishing releases.

## Hooks

Package hooks live in `hooks/` and run **sandboxed** (namespaces, seccomp,
Landlock, resource limits — the same isolation `hpm run` uses for the app
itself):

| Hook | Runs | Blocks install/remove on failure? |
|---|---|---|
| `pre-install` | before install | yes |
| `post-install` | after install | no |
| `pre-remove` | before removal | yes |
| `post-remove` | after removal | no |
| `post-update` | after update | no |

Hooks never get network access by default, even if the package itself declares
`sandbox.network = true` — that only applies to the app, not its install-time
scripts. If a hook genuinely needs network (e.g. registering with an external
service on first install), declare it explicitly and narrowly:

```
[sandbox]
-> hooks_network => true
```

### Writing hooks (Wren only)

A hook is a [Wren](https://wren.io) script: `hooks/pre-install.wren`,
`hooks/post-install.wren`, `hooks/pre-remove.wren`, `hooks/post-remove.wren`,
`hooks/post-update.wren`. Extra `hooks/<name>.wren` files are helper modules you
can `import "<name>" for Thing`. Nothing else is available: no shell, no
Ruby/Python/Hacker Lang, no `io`/`os` modules, no `Meta.eval`. Packages with
hooks in another language fail `hpm build`, `hpm dev` and `hpm install`.

```wren
import "hpm" for Hpm

Hpm.log("installing %(Hpm.pkgName) %(Hpm.pkgVersion)")
if (Hpm.oldVersion != null) Hpm.log("upgrading from %(Hpm.oldVersion)")

var share = Hpm.join(Hpm.home, ".local/share/applications")
if (Hpm.isDir(share) && Hpm.which("update-desktop-database") != null) {
  Hpm.exec("update-desktop-database", [share])
}
```

The `Hpm` class: `pkgName pkgVersion oldVersion storePath hookType hasNetwork
home arch env(n) now sleep(ms)` · `log warn fail exit` · `exists isFile isDir
isLink size read write append mkdir remove removeAll copy move symlink chmod
list realpath which join` · `exec capture run` (argv lists only).
`capture` returns `[exitCode, stdout]` (a number and a string). The implementation is
[`source-code/wren_host.h#`](source-code/wren_host.h#).

Hooks run in the sandbox of the table above; on top of that the host checks
every path against the hook's allowed roots (package dir, `/tmp`, the manifest's
`sandbox.filesystem`; read-only `/usr /lib /etc /bin /sbin`), so even a kernel
without Landlock cannot be used to write elsewhere. `Hpm.exec` refuses shells,
script interpreters and `#!` scripts.

## Package format

```
info.hk          Manifest: name, version, bins, deps, conflicts, sandbox, tags
build.toml        Build/download instructions (optional — see BuildConfig)
contents/         Pre-built files (skip build.toml if you ship these directly)
hooks/            Wren only: pre-install / post-install / pre-remove / post-remove / post-update .wren
info.hk.sig       GPG signature (optional)
```

## Recipes

A `[recipe]` section in `info.hk` installs tools without scripts
(package definitions: `repo/packages/`).

| Key | Meaning |
|---|---|
| `asset.N => "URL SHA256 DEST"` | download into the package; checksum required |
| `git.N => "URL TAG SUBDIR DEST"` | copy a directory from a tagged repo |
| `flatpak => ids` | `flatpak --user` from Flathub |
| `box`, `box_image`, `box_packages`, `box_export`, `box_privileged` | rootless distrobox (pacman) |
| `apt`, `dnf`, `system.N`, `service`, `session.N` | changes to `/` — **always asks first** |
| `sddm.N => "DIR Name"`, `sddm_theme => Name` | SDDM theme in `/usr/local` — asks first |
| `unpack.N => "URL SHA256 DIR"` | download an archive and extract it into the package |
| `extract.N => "ARCHIVE DIR"` | extract an archive shipped inside the package |
| `tree.N => "DIR ~/path"` | copy a directory, only if the target does not exist |
| `replace.N => "FILE ~/path"` | replace a user file; the original is backed up and restored on remove |
| `kconfig.N => "~/file Group/Sub key value"` | set one INI key; restored on remove |
| `requires => programs`, `distro => hackeros`, `note => text` | preconditions and a message |
| `config.N => "SRC ~/path"` | never overwrites an existing file |
| `init => "bin/prog arg"` | one-off first run |
| `unavailable => reason` | listed, but refuses to install |

`hpm remove` reverts only what hpm itself added (receipts in
`~/.hackeros/hpm/db/receipts/`). Anything already on the system is left alone,
including packages installed earlier by `hacker unpack`. `HPM_YES=1` answers
yes to the system prompts.

### Versions from the HackerOS manifest

A single-file entry with `manifest => "<tool>"` in `[recipe]` has **no**
`version` and no binary URLs in its `info.hk`. hpm reads the version from
[`packages/manifest.hk`](https://github.com/HackerOS-Linux-System/HackerOS/blob/main/packages/manifest.hk)
and builds the URLs from `upstream.N => "REPO FILE DEST"` and
`upstream_git.N => "REPO.git SUBDIR DEST"`. Releasing a new version only needs a
manifest change.

The SHA-256 of each file comes from the GitHub API at install time. If GitHub
does not answer (rate limit), the install stops; `HPM_ALLOW_UNVERIFIED=1`
overrides that. `HPM_MANIFEST_URL` points hpm at another manifest.

## LegendaryOS

hpm detects the system from `/etc/os-release`. On Fedora based systems it uses
`dnf` package names (`rpm_deps` in `[build]`/`[runtime]`, `dnf` in `[recipe]`).
On atomic systems it installs them with `rpm-ostree` (which blocks
`bootc upgrade` while they are layered, so hpm asks first) and puts system
files under `/usr/local/share`.

## Security model

- Every package runs sandboxed by default (Linux namespaces + seccomp +
  Landlock + resource limits), degrading gracefully layer-by-layer when the
  host/container doesn't support a given primitive rather than refusing to run
  at all.
- Hooks get the same sandboxing, network-isolated by default (see above).
- `hpm install` resolves and conflict-checks every package in a batch *before*
  installing any of them.
- `.hpm` archives fetched via `--release` are checksum-verified when a
  `.sha256` asset is published alongside them, and can be GPG-signed.

## Building from source

```sh
sudo apt install g++ git libarchive-dev nettle-dev libacl1-dev libattr1-dev \
  libbz2-dev libzstd-dev liblz4-dev liblzma-dev zlib1g-dev libseccomp-dev libsqlite3-dev
bit install        # H# libraries from Bit.hk
bit build          # runs scripts/prepare-mwren.sh first (needs network once)
hpm dev test       # self-tests
```

Runtime: `git` and `curl`. Optional: `squashfs-tools` (compressed store),
`squashfuse` + `fuse3` (mount instead of extract), `flatpak`, `distrobox`
(recipes that use them). `HPM_SQUASH_COMP=xz|gzip`, `HPM_SQUASH_LEVEL=<n>`.

## Known limitations (being worked on)

- `git` and `curl` are still external programs (static libgit2/libcurl+TLS were
  out of scope for this change).

- No full dependency SAT solver yet — conflicts are checked, but hpm won't
  automatically pick alternate versions to resolve them.
- State/history is still a JSON file under `~/.hackeros/hpm/db/`, not a real
  embedded database.
- `hpm upgrade` (upgrading hpm itself) still uses system paths and may need
  `sudo` — everything else doesn't.

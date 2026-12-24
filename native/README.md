# native/ — libhpm_native.a

One merged **static** archive that hpm links with `extern static [c, "hpm_native"]`
(`source-code/native.h#`). It contains

| Part | Source | Replaces |
|---|---|---|
| squashfs writer | `libsquashfs` (squashfs-tools-ng) | `mksquashfs` |
| squashfs reader + FUSE mount | `libsquashfuse_ll`, `libfuse3` | `unsquashfs`, `squashfuse`, `fusermount -u` |
| tar / zip extraction | `libarchive` | `tar`, `unzip` |
| compressors | zstd, lz4, xz, zlib, lzo2, bz2 | — |
| Wren 0.4.0 VM + hook host | `third_party/wren` (vendored, MIT) + `hpm_wren.c` | hook interpreters (sh, rb, py, hl) |

Everything except Wren comes from the distro `-dev` packages (their `.a` files are
merged by `Makefile`); Wren is vendored (same pin as bit's `scripts/build-wren.sh`).

```sh
make            # build/libhpm_native.a
make check      # tests/run.sh — squashfs vs unsquashfs, Wren host + escape attempts,
                # archives (+ path traversal), real FUSE mount when permitted
```

## Hook API (`import "hpm" for Hpm`)

Hooks are `hooks/<name>.wren`; helpers are `hooks/<module>.wren` (`import "<module>" for X`,
module name `[A-Za-z0-9_-]+`, loaded only from the hooks directory).

| Group | Members |
|---|---|
| Context | `pkgName pkgVersion oldVersion(null unless update) storePath hookType hasNetwork home arch` · `env(name)` (only `HPM_*`, `HOME USER LOGNAME LANG PATH TMPDIR XDG_*`) · `now` · `sleep(ms)` (≤30 s) |
| Output | `log(x)` `warn(x)` · `fail(x)` (exit 1) · `exit(code)` |
| Files | `exists isFile isDir isLink size read(≤16 MiB) write append mkdir(-p) remove removeAll copy move symlink chmod(path, mode) list realpath` · `join(a,b)` · `which(name)` |
| Processes | `exec(prog, [args])` → exit code · `capture(prog, [args])` → `[code, stdout]` · `run(prog, [args])` aborts the hook on non-zero. argv only — **no shell**. |

Exit codes seen by hpm: `0` ok · `1` `Hpm.fail`/`exit(1)` · `65` compile error · `70` runtime error ·
`124` timeout (60 s). `pre-install`/`pre-remove` failures block the operation; the others only warn.

### Sandbox, in layers

1. hpm forks, then applies network isolation, rlimits, **Landlock** and **seccomp**, and only then
   runs the VM in that child (`sandbox::run_hook_sandboxed`).
2. The host re-checks every path in `Hpm.*` against `HPM_HOOK_RW` (package dir, `/tmp`, manifest
   `sandbox.filesystem`) / `HPM_HOOK_RO` (`/usr /lib /lib64 /etc /bin /sbin`), resolving `..` and
   symlinks — so a kernel without Landlock still cannot be abused through the host API.
   `removeAll` refuses paths with < 3 components and the package directory itself.
3. Policy guard (not a security boundary — layers 1–2 are): `exec` refuses shells, script
   interpreters, `env`/`xargs`/`busybox` trampolines and any file starting with `#!`, so other
   languages cannot be smuggled in through the back door. Real binaries are fine.
4. The VM has no `Meta`, no `Random`, no `io`/`os`/`timer` modules and cannot declare foreign
   methods; imports resolve to `hpm` or a sibling `.wren` file only.

## Known limits

* **lz4 is read-only.** libsquashfs 1.2.0 writes a 4-byte id block as a 5-byte "compressed" lz4
  block; `unsquashfs` rejects such images. `hpm_squash_pack` therefore supports zstd (default), xz, gzip.
* FUSE needs `/dev/fuse` and the system `fusermount3` (libfuse invokes it for unprivileged mounts);
  `squash::ensure_mounted` falls back to extracting the image when mounting is impossible.
* Static glibc prints a harmless linker warning for `dlopen` in libfuse3's module loader (unused).

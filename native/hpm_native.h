#ifndef HPM_NATIVE_H
#define HPM_NATIVE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Last error message of the calling thread/process (never NULL). */
const char *hpm_last_error(void);

/* ── squashfs ──────────────────────────────────────────────────────── */

/* Pack directory `src_dir` into the squashfs image `out_image`.
 * comp: "zstd" (default when NULL/""), "xz", "gzip". (lz4 images can be READ but
 * not written: libsquashfs 1.2.0 emits metadata blocks squashfs-tools rejects.)
 * level: compressor level, 0 = library default (zstd: 15).
 * Regular files, directories and symlinks are stored; sockets, fifos and
 * device nodes are skipped. Very large directories (extended dir inodes) work. */
int hpm_squash_pack(const char *src_dir, const char *out_image, const char *comp, int level);

/* Unpack `image` into the (existing or creatable) directory `dest_dir`.
 * Used when FUSE is unavailable and by `hpm verify`. */
int hpm_squash_extract(const char *image, const char *dest_dir);

/* Cheap validity probe: 0 when `image` is a readable squashfs image. */
int hpm_squash_probe(const char *image);

/* Mount `image` read-only on `mountpoint` through an in-process FUSE daemon
 * (fork + setsid; no squashfuse binary needed). Needs /dev/fuse and the
 * distro's fusermount3 helper (libfuse calls it for unprivileged mounts).
 * `pidfile` (may be NULL) receives the daemon pid, used by hpm_squash_unmount. */
int hpm_squash_mount(const char *image, const char *mountpoint, const char *pidfile);

/* 1 when something is mounted exactly at `mountpoint`, else 0. Reads
 * /proc/self/mountinfo here because H#'s fs::read() returns "" for procfs files. */
int hpm_squash_is_mounted(const char *mountpoint);

/* Stop the daemon recorded in `pidfile` (SIGTERM, waits up to ~5 s) and fall
 * back to umount2(MNT_DETACH) when running as root. */
int hpm_squash_unmount(const char *mountpoint, const char *pidfile);

/* ── archives ─────────────────────────────────────────────────────── */

/* Extract a tar(.gz|.bz2|.xz|.zst|.lz4) or zip archive into `dest_dir`,
 * dropping `strip_components` leading path components (like tar's flag).
 * Refuses absolute paths, "..", device nodes and symlinks that leave dest. */
int hpm_archive_extract(const char *archive, const char *dest_dir, int strip_components);

/* ── Wren hooks ───────────────────────────────────────────────────── */

/* Run one Wren hook script. Meant to be called in the sandboxed child
 * process (after Landlock/seccomp/rlimits are applied). Never shells out:
 * the host exposes a fixed `Hpm` class (see native/README.md).
 * Returns the process exit code the hook asked for:
 *   0 ok · 1 Hpm.fail / Hpm.exit(1) · 65 compile error · 70 runtime error. */
int hpm_wren_run_hook(const char *script_path);

/* Syntax-check a script without running it (hpm build / hpm dev).
 * Returns 0 when it compiles; the message is in hpm_last_error(). */
int hpm_wren_check(const char *script_path);

#ifdef __cplusplus
}
#endif
#endif

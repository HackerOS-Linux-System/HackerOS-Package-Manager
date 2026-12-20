#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "hpm_native.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FUSE_USE_VERSION 32
#include <squashfuse/ll.h>
#include <squashfuse/squashfuse.h>
#include <squashfuse/traverse.h>
#include <fuse_lowlevel.h>

extern void hpm_set_error(const char *fmt, ...);

static int fail(int code, const char *fmt, ...) {
	char buf[480];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	hpm_set_error("%s", buf);
	return code;
}

static char *xstrdup(const char *s) {
	char *r = strdup(s);
	if (!r) { fprintf(stderr, "hpm: out of memory\n"); exit(70); }
	return r;
}

static char *join_path(const char *a, const char *b) {
	size_t la = strlen(a), lb = strlen(b);
	char *r = malloc(la + lb + 2);
	if (!r) { fprintf(stderr, "hpm: out of memory\n"); exit(70); }
	memcpy(r, a, la);
	r[la] = '/';
	memcpy(r + la + 1, b, lb + 1);
	return r;
}

/* ═══════════════════════ EXTRACT / PROBE ════════════════════════════ */

int hpm_squash_probe(const char *image) {
	sqfs fs;
	memset(&fs, 0, sizeof fs);
	sqfs_err e = sqfs_open_image(&fs, image, 0);
	if (e != SQFS_OK) return fail(-1, "%s is not a readable squashfs image (code %d)", image, (int)e);
	sqfs_destroy(&fs);
	return 0;
}

static int mkdir_p(const char *path, mode_t mode) {
	char *tmp = xstrdup(path);
	size_t len = strlen(tmp);
	if (len > 1 && tmp[len - 1] == '/') tmp[--len] = 0;
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) { free(tmp); return -1; }
			*p = '/';
		}
	}
	int r = mkdir(tmp, mode);
	if (r != 0 && errno == EEXIST) r = 0;
	free(tmp);
	return r;
}

/* A path coming out of an image must never escape dest. */
static int safe_rel(const char *p) {
	if (!*p || p[0] == '/') return 0;
	const char *s = p;
	while (*s) {
		const char *e = strchr(s, '/');
		size_t l = e ? (size_t)(e - s) : strlen(s);
		if (l == 2 && s[0] == '.' && s[1] == '.') return 0;
		if (!e) break;
		s = e + 1;
	}
	return 1;
}

static int extract_file(sqfs *fs, sqfs_inode *ino, const char *out, mode_t perm) {
	int fd = open(out, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) return fail(-1, "extract: cannot create %s: %s", out, strerror(errno));
	static char buf[1 << 17];
	sqfs_off_t off = 0;
	for (;;) {
		sqfs_off_t want = sizeof buf;
		if (sqfs_read_range(fs, ino, off, &want, buf) != SQFS_OK) {
			close(fd);
			return fail(-1, "extract: read error in %s", out);
		}
		if (want <= 0) break;
		for (sqfs_off_t done = 0; done < want;) {
			ssize_t w = write(fd, buf + done, (size_t)(want - done));
			if (w < 0) {
				if (errno == EINTR) continue;
				close(fd);
				return fail(-1, "extract: write %s: %s", out, strerror(errno));
			}
			done += w;
		}
		off += want;
	}
	if (fchmod(fd, perm) != 0) { /* best effort */ }
	close(fd);
	return 0;
}

int hpm_squash_extract(const char *image, const char *dest_dir) {
	sqfs fs;
	memset(&fs, 0, sizeof fs);
	if (sqfs_open_image(&fs, image, 0) != SQFS_OK)
		return fail(-1, "extract: cannot open squashfs image %s", image);
	if (mkdir_p(dest_dir, 0755) != 0) {
		sqfs_destroy(&fs);
		return fail(-1, "extract: cannot create %s: %s", dest_dir, strerror(errno));
	}

	sqfs_traverse trv;
	if (sqfs_traverse_open(&trv, &fs, sqfs_inode_root(&fs)) != SQFS_OK) {
		sqfs_destroy(&fs);
		return fail(-1, "extract: cannot read image tree");
	}
	int rc = 0;
	sqfs_err te = SQFS_OK;
	while (sqfs_traverse_next(&trv, &te) && te == SQFS_OK) {
		if (trv.dir_end) continue;
		if (!safe_rel(trv.path)) { rc = fail(-1, "extract: unsafe path in image: %s", trv.path); break; }

		char *out = join_path(dest_dir, trv.path);
		sqfs_inode ino;
		if (sqfs_inode_get(&fs, &ino, trv.entry.inode) != SQFS_OK) {
			free(out);
			rc = fail(-1, "extract: bad inode for %s", trv.path);
			break;
		}
		mode_t perm = ino.base.mode & 07777;
		int t = ino.base.inode_type;
		if (t == SQUASHFS_DIR_TYPE || t == SQUASHFS_LDIR_TYPE) {
			if (mkdir_p(out, perm | 0700) != 0) rc = fail(-1, "extract: mkdir %s: %s", out, strerror(errno));
		} else if (t == SQUASHFS_REG_TYPE || t == SQUASHFS_LREG_TYPE) {
			rc = extract_file(&fs, &ino, out, perm);
		} else if (t == SQUASHFS_SYMLINK_TYPE || t == 10 /* LSYMLINK */) {
			size_t sz = 0;
			if (sqfs_readlink(&fs, &ino, NULL, &sz) == SQFS_OK) {
				char *tgt = malloc(sz + 1);
				if (tgt && sqfs_readlink(&fs, &ino, tgt, &sz) == SQFS_OK) {
					unlink(out);
					if (symlink(tgt, out) != 0) rc = fail(-1, "extract: symlink %s: %s", out, strerror(errno));
				} else rc = fail(-1, "extract: bad symlink %s", trv.path);
				free(tgt);
			}
		} /* devices/fifos/sockets are never packed */
		free(out);
		if (rc) break;
	}
	if (!rc && te != SQFS_OK) rc = fail(-1, "extract: image is corrupt (code %d)", (int)te);
	sqfs_traverse_close(&trv);
	sqfs_destroy(&fs);
	return rc;
}

/* ═══════════════════════════ FUSE MOUNT ═════════════════════════════ */

static struct fuse_session *g_session;

static void on_term(int sig) {
	(void)sig;
	if (g_session) fuse_session_exit(g_session);
}

static int fuse_daemon(const char *image, const char *mountpoint, int notify_fd) {
	sqfs_ll *ll = sqfs_ll_open(image, 0);
	if (!ll) { (void)!write(notify_fd, "Ecannot open squashfs image", 27); return 1; }

	struct fuse_lowlevel_ops ops;
	memset(&ops, 0, sizeof ops);
	ops.getattr = sqfs_ll_op_getattr;
	ops.opendir = sqfs_ll_op_opendir;
	ops.releasedir = sqfs_ll_op_releasedir;
	ops.readdir = sqfs_ll_op_readdir;
	ops.lookup = sqfs_ll_op_lookup;
	ops.open = sqfs_ll_op_open;
	ops.create = sqfs_ll_op_create;
	ops.release = sqfs_ll_op_release;
	ops.read = sqfs_ll_op_read;
	ops.readlink = sqfs_ll_op_readlink;
	ops.listxattr = sqfs_ll_op_listxattr;
	ops.getxattr = sqfs_ll_op_getxattr;
	ops.forget = sqfs_ll_op_forget;
	ops.statfs = stfs_ll_op_statfs;
	ops.init = sqfs_ll_op_init;

	char *argv[] = { "hpm-squashfs", "-o", "ro,nosuid,nodev,fsname=hpm", NULL };
	struct fuse_args args = FUSE_ARGS_INIT(3, argv);
	sqfs_ll_chan ch;
	if (sqfs_ll_mount(&ch, mountpoint, &args, &ops, sizeof ops, ll) != SQFS_OK) {
		(void)!write(notify_fd, "Ecannot mount via FUSE (is /dev/fuse available and fusermount3 installed?)", 73);
		sqfs_ll_destroy(ll);
		free(ll);
		return 1;
	}

	g_session = ch.session;
	struct sigaction sa;
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = on_term;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	(void)!write(notify_fd, "K", 1);
	close(notify_fd);

	int rc = fuse_session_loop(ch.session);
	sqfs_ll_unmount(&ch, mountpoint);
	sqfs_ll_destroy(ll);
	free(ll);
	return rc == 0 ? 0 : 1;
}

int hpm_squash_mount(const char *image, const char *mountpoint, const char *pidfile) {
	if (!image || !mountpoint) return fail(-1, "mount: missing argument");
	if (hpm_squash_probe(image) != 0) return -1;

	int pfd[2];
	if (pipe2(pfd, O_CLOEXEC) != 0) return fail(-1, "mount: pipe: %s", strerror(errno));
	fflush(NULL);
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return fail(-1, "mount: fork: %s", strerror(errno));
	}
	if (pid == 0) {
		close(pfd[0]);
		setsid();
		int dn = open("/dev/null", O_RDWR);
		if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
		_exit(fuse_daemon(image, mountpoint, pfd[1]));
	}
	close(pfd[1]);

	struct pollfd p = { .fd = pfd[0], .events = POLLIN };
	char buf[160];
	memset(buf, 0, sizeof buf);
	int pr = poll(&p, 1, 15000);
	ssize_t n = pr > 0 ? read(pfd[0], buf, sizeof buf - 1) : 0;
	close(pfd[0]);

	if (n > 0 && buf[0] == 'K') {
		if (pidfile && *pidfile) {
			FILE *f = fopen(pidfile, "w");
			if (f) { fprintf(f, "%d\n", (int)pid); fclose(f); }
		}
		return 0;
	}
	int st;
	if (waitpid(pid, &st, WNOHANG) == 0) kill(pid, SIGKILL), waitpid(pid, &st, 0);
	return fail(-1, "mount: %s", n > 1 ? buf + 1 : "FUSE daemon did not start (timeout)");
}

static int path_is_mounted(const char *mp) {
	FILE *f = fopen("/proc/self/mountinfo", "r");
	if (!f) return 0;
	char *line = NULL;
	size_t cap = 0;
	int found = 0;
	size_t mlen = strlen(mp);
	while (getline(&line, &cap, f) > 0) {
		/* fields: id parent major:minor root mountpoint ... */
		char *p = line;
		for (int i = 0; i < 4 && p; i++) { p = strchr(p, ' '); if (p) p++; }
		if (p && !strncmp(p, mp, mlen) && (p[mlen] == ' ')) { found = 1; break; }
	}
	free(line);
	fclose(f);
	return found;
}

int hpm_squash_is_mounted(const char *mountpoint) {
	if (!mountpoint) return 0;
	char rb[PATH_MAX];
	/* mountinfo lists canonical paths; the store dir may be reached through a symlink */
	return path_is_mounted(realpath(mountpoint, rb) ? rb : mountpoint);
}

int hpm_squash_unmount(const char *mountpoint, const char *pidfile) {
	if (!mountpoint) return fail(-1, "unmount: missing argument");
	if (!path_is_mounted(mountpoint)) {
		if (pidfile && *pidfile) unlink(pidfile);
		return 0;
	}
	if (pidfile && *pidfile) {
		FILE *f = fopen(pidfile, "r");
		int pid = 0;
		if (f) { if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f); }
		if (pid > 1 && kill(pid, SIGTERM) == 0) {
			for (int i = 0; i < 50; i++) {
				if (!path_is_mounted(mountpoint)) {
					waitpid(pid, NULL, WNOHANG); /* reap it when it is our child; harmless otherwise */
					unlink(pidfile);
					return 0;
				}
				struct timespec ts = { 0, 100 * 1000 * 1000 };
				nanosleep(&ts, NULL);
			}
		}
	}
	if (umount2(mountpoint, MNT_DETACH) == 0) {
		if (pidfile && *pidfile) unlink(pidfile);
		return 0;
	}
	return fail(-1, "unmount: %s is still mounted (%s)", mountpoint, strerror(errno));
}

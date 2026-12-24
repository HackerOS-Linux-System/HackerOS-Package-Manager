#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "hpm_native.h"

#include <archive.h>
#include <archive_entry.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

extern void hpm_set_error(const char *fmt, ...);

static int fail(const char *fmt, ...) {
	char buf[480];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	hpm_set_error("%s", buf);
	return -1;
}

/* Drop `strip` leading components. Returns NULL when nothing is left. */
static const char *strip_path(const char *p, int strip) {
	while (*p == '/') p++;
	while (strip-- > 0) {
		const char *s = strchr(p, '/');
		if (!s) return NULL;
		p = s + 1;
		while (*p == '/') p++;
	}
	return *p ? p : NULL;
}

static int path_is_safe(const char *p) {
	if (!*p || p[0] == '/') return 0;
	for (const char *s = p; *s;) {
		const char *e = strchr(s, '/');
		size_t l = e ? (size_t)(e - s) : strlen(s);
		if (l == 2 && s[0] == '.' && s[1] == '.') return 0;
		if (!e) break;
		s = e + 1;
	}
	return 1;
}

/* A symlink target is acceptable when, resolved lexically from the link's own
 * directory, it stays inside the extraction root. */
static int link_target_is_safe(const char *entry_path, const char *target) {
	if (!target || !*target) return 0;
	if (target[0] == '/') return 0;
	int depth = 0;
	for (const char *s = entry_path; *s;) {
		const char *e = strchr(s, '/');
		if (!e) break; /* last component is the link itself */
		if (e != s) depth++;
		s = e + 1;
	}
	for (const char *s = target; *s;) {
		const char *e = strchr(s, '/');
		size_t l = e ? (size_t)(e - s) : strlen(s);
		if (l == 2 && s[0] == '.' && s[1] == '.') { if (--depth < 0) return 0; }
		else if (l > 0 && !(l == 1 && s[0] == '.')) depth++;
		if (!e) break;
		s = e + 1;
	}
	return 1;
}

int hpm_archive_extract(const char *archive_path, const char *dest_dir, int strip_components) {
	if (!archive_path || !dest_dir) return fail("archive: missing argument");
	if (strip_components < 0) strip_components = 0;
	if (mkdir(dest_dir, 0755) != 0 && errno != EEXIST) return fail("archive: cannot create %s: %s", dest_dir, strerror(errno));

	struct archive *a = archive_read_new();
	struct archive *w = archive_write_disk_new();
	if (!a || !w) return fail("archive: out of memory");

	/* explicit list: avoids xar (libxml2) and filters that spawn external programs */
	archive_read_support_filter_gzip(a);
	archive_read_support_filter_bzip2(a);
	archive_read_support_filter_xz(a);
	archive_read_support_filter_zstd(a);
	archive_read_support_filter_lz4(a);
	archive_read_support_format_tar(a);
	archive_read_support_format_zip(a);

	archive_write_disk_set_options(w, ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM |
	                                      ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SECURE_SYMLINKS);
	/* (entry paths are validated by path_is_safe() BEFORE the absolute dest_dir prefix is added,
	 *  so SECURE_NOABSOLUTEPATHS — which would reject our own prefix — is not used) */

	int rc = 0;
	if (archive_read_open_filename(a, archive_path, 1 << 16) != ARCHIVE_OK) {
		rc = fail("archive: cannot open %s: %s", archive_path, archive_error_string(a));
		goto done;
	}

	struct archive_entry *e;
	int r;
	while ((r = archive_read_next_header(a, &e)) == ARCHIVE_OK || r == ARCHIVE_WARN) {
		const char *orig = archive_entry_pathname(e);
		const char *rel = orig ? strip_path(orig, strip_components) : NULL;
		if (!rel) { archive_read_data_skip(a); continue; } /* entirely stripped (e.g. the top dir itself) */
		if (!path_is_safe(rel)) { rc = fail("archive: unsafe path '%s'", orig); break; }

		unsigned type = archive_entry_filetype(e);
		if (type != AE_IFREG && type != AE_IFDIR && type != AE_IFLNK) { archive_read_data_skip(a); continue; }

		const char *lt = archive_entry_symlink(e);
		if (type == AE_IFLNK && !link_target_is_safe(rel, lt)) {
			rc = fail("archive: symlink '%s' -> '%s' points outside the package", rel, lt ? lt : "");
			break;
		}
		const char *hl = archive_entry_hardlink(e);
		if (hl) {
			const char *hrel = strip_path(hl, strip_components);
			if (!hrel || !path_is_safe(hrel)) { rc = fail("archive: unsafe hardlink in '%s'", orig); break; }
			char *hfull = NULL;
			if (asprintf(&hfull, "%s/%s", dest_dir, hrel) < 0) { rc = fail("archive: out of memory"); break; }
			archive_entry_set_hardlink(e, hfull);
			free(hfull);
		}

		char *full = NULL;
		if (asprintf(&full, "%s/%s", dest_dir, rel) < 0) { rc = fail("archive: out of memory"); break; }
		archive_entry_set_pathname(e, full);
		free(full);
		archive_entry_set_mode(e, archive_entry_mode(e) & ~(unsigned)(S_ISUID | S_ISGID | S_ISVTX));
		archive_entry_set_uid(e, 0);
		archive_entry_set_gid(e, 0);
		archive_entry_set_uname(e, NULL);
		archive_entry_set_gname(e, NULL);

		if (archive_write_header(w, e) != ARCHIVE_OK) {
			rc = fail("archive: %s", archive_error_string(w));
			break;
		}
		if (archive_entry_size(e) > 0 || type == AE_IFREG) {
			const void *buf;
			size_t len;
			la_int64_t off;
			while ((r = archive_read_data_block(a, &buf, &len, &off)) == ARCHIVE_OK) {
				if (archive_write_data_block(w, buf, len, off) != ARCHIVE_OK) { rc = fail("archive: %s", archive_error_string(w)); break; }
			}
			if (rc) break;
			if (r != ARCHIVE_EOF) { rc = fail("archive: %s", archive_error_string(a)); break; }
		}
		archive_write_finish_entry(w);
	}
	if (!rc && r != ARCHIVE_EOF) rc = fail("archive: %s", archive_error_string(a));

done:
	archive_read_close(a);
	archive_read_free(a);
	archive_write_close(w);
	archive_write_free(w);
	return rc;
}

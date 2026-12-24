#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "hpm_native.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <sqfs/block_processor.h>
#include <sqfs/block_writer.h>
#include <sqfs/compressor.h>
#include <sqfs/dir_writer.h>
#include <sqfs/error.h>
#include <sqfs/frag_table.h>
#include <sqfs/id_table.h>
#include <sqfs/inode.h>
#include <sqfs/io.h>
#include <sqfs/meta_writer.h>
#include <sqfs/predef.h>
#include <sqfs/super.h>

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

/* ═════════════════════════════ PACK ═════════════════════════════════ */

#define HPM_BLOCK_SIZE 131072u

typedef struct node node;
struct node {
	char *name;
	char *path;
	struct stat st;
	char kind; /* 'd' 'f' 'l' */
	char *target; /* symlinks */
	node **kids;
	size_t nkids, capkids;
	sqfs_inode_generic_t *inode;
	sqfs_u32 inum;
	sqfs_u64 iref;
};

typedef struct {
	sqfs_file_t *file;
	sqfs_compressor_t *cmp;
	sqfs_id_table_t *ids;
	sqfs_block_writer_t *bw;
	sqfs_frag_table_t *frags;
	sqfs_block_processor_t *proc;
	sqfs_meta_writer_t *im, *dm;
	sqfs_dir_writer_t *dw;
	sqfs_super_t super;
	sqfs_u32 next_inum;
	sqfs_u32 inode_count;
	int err;
} pack_ctx;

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

static void node_free(node *n) {
	if (!n) return;
	for (size_t i = 0; i < n->nkids; i++) node_free(n->kids[i]);
	free(n->kids);
	free(n->name);
	free(n->path);
	free(n->target);
	free(n->inode);
	free(n);
}

static int cmp_nodes(const void *a, const void *b) {
	return strcmp((*(node *const *)a)->name, (*(node *const *)b)->name);
}

static node *scan(const char *path, const char *name, int *err) {
	struct stat st;
	if (lstat(path, &st) != 0) {
		*err = fail(-1, "lstat %s: %s", path, strerror(errno));
		return NULL;
	}
	char kind = 0;
	if (S_ISDIR(st.st_mode)) kind = 'd';
	else if (S_ISREG(st.st_mode)) kind = 'f';
	else if (S_ISLNK(st.st_mode)) kind = 'l';
	else return NULL; /* sockets, fifos, devices: skipped */

	node *n = calloc(1, sizeof *n);
	if (!n) { *err = fail(-1, "out of memory"); return NULL; }
	n->name = xstrdup(name);
	n->path = xstrdup(path);
	n->st = st;
	n->kind = kind;

	if (kind == 'l') {
		char buf[PATH_MAX + 1];
		ssize_t len = readlink(path, buf, PATH_MAX);
		if (len < 0) {
			*err = fail(-1, "readlink %s: %s", path, strerror(errno));
			node_free(n);
			return NULL;
		}
		buf[len] = 0;
		n->target = xstrdup(buf);
	} else if (kind == 'd') {
		DIR *d = opendir(path);
		if (!d) {
			*err = fail(-1, "opendir %s: %s", path, strerror(errno));
			node_free(n);
			return NULL;
		}
		struct dirent *e;
		while ((e = readdir(d)) != NULL) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			char *child = join_path(path, e->d_name);
			node *k = scan(child, e->d_name, err);
			free(child);
			if (*err) { closedir(d); node_free(n); return NULL; }
			if (!k) continue;
			if (n->nkids == n->capkids) {
				n->capkids = n->capkids ? n->capkids * 2 : 8;
				n->kids = realloc(n->kids, n->capkids * sizeof *n->kids);
				if (!n->kids) { closedir(d); *err = fail(-1, "out of memory"); return NULL; }
			}
			n->kids[n->nkids++] = k;
		}
		closedir(d);
		qsort(n->kids, n->nkids, sizeof *n->kids, cmp_nodes);
	}
	return n;
}

/* inode numbers: post-order, children before parents; root is last */
static void number_nodes(pack_ctx *c, node *n) {
	for (size_t i = 0; i < n->nkids; i++) number_nodes(c, n->kids[i]);
	n->inum = ++c->next_inum;
	c->inode_count++;
}

static int fill_base(pack_ctx *c, node *n, sqfs_inode_generic_t *ino, sqfs_u16 typebits) {
	sqfs_u16 uidx, gidx;
	if (sqfs_id_table_id_to_index(c->ids, (sqfs_u32)n->st.st_uid, &uidx) ||
	    sqfs_id_table_id_to_index(c->ids, (sqfs_u32)n->st.st_gid, &gidx))
		return fail(-1, "too many distinct uid/gid values in %s", n->path);
	ino->base.mode = (sqfs_u16)(typebits | (n->st.st_mode & 07777));
	ino->base.uid_idx = uidx;
	ino->base.gid_idx = gidx;
	ino->base.mod_time = n->st.st_mtime < 0 ? 0 : (sqfs_u32)n->st.st_mtime;
	ino->base.inode_number = n->inum;
	return 0;
}

/* Stream every regular file through the block processor. */
static int add_files(pack_ctx *c, node *n) {
	if (n->kind == 'f') {
		int fd = open(n->path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
		if (fd < 0) return fail(-1, "open %s: %s", n->path, strerror(errno));
		if (sqfs_block_processor_begin_file(c->proc, &n->inode, NULL, 0)) {
			close(fd);
			return fail(-1, "begin_file %s", n->path);
		}
		static unsigned char buf[HPM_BLOCK_SIZE];
		for (;;) {
			ssize_t r = read(fd, buf, sizeof buf);
			if (r < 0) {
				if (errno == EINTR) continue;
				close(fd);
				return fail(-1, "read %s: %s", n->path, strerror(errno));
			}
			if (r == 0) break;
			if (sqfs_block_processor_append(c->proc, buf, (size_t)r)) {
				close(fd);
				return fail(-1, "compress %s", n->path);
			}
		}
		close(fd);
		if (sqfs_block_processor_end_file(c->proc)) return fail(-1, "end_file %s", n->path);
	}
	for (size_t i = 0; i < n->nkids; i++)
		if (add_files(c, n->kids[i])) return -1;
	return 0;
}

static int emit_inode(pack_ctx *c, node *n, sqfs_inode_generic_t *ino) {
	sqfs_u64 blk;
	sqfs_u32 off;
	sqfs_meta_writer_get_position(c->im, &blk, &off);
	n->iref = (blk << 16) | off;
	if (sqfs_meta_writer_write_inode(c->im, ino)) return fail(-1, "write inode %s", n->path);
	return 0;
}

static int write_tree(pack_ctx *c, node *n, node *parent) {
	for (size_t i = 0; i < n->nkids; i++)
		if (write_tree(c, n->kids[i], n)) return -1;

	if (n->kind == 'f') {
		if (!n->inode) return fail(-1, "internal: no inode for %s", n->path);
		if (fill_base(c, n, n->inode, 0)) return -1;
		n->inode->base.mode = (sqfs_u16)(S_IFREG | (n->st.st_mode & 07777));
		return emit_inode(c, n, n->inode);
	}

	if (n->kind == 'l') {
		size_t len = strlen(n->target);
		sqfs_inode_generic_t *ino = calloc(1, sizeof *ino + len);
		if (!ino) return fail(-1, "out of memory");
		ino->base.type = SQFS_INODE_SLINK;
		ino->data.slink.nlink = 1;
		ino->data.slink.target_size = (sqfs_u32)len;
		ino->payload_bytes_available = (sqfs_u32)len;
		ino->payload_bytes_used = (sqfs_u32)len;
		memcpy(ino->extra, n->target, len);
		if (fill_base(c, n, ino, 0)) { free(ino); return -1; }
		ino->base.mode = (sqfs_u16)(S_IFLNK | 0777);
		int r = emit_inode(c, n, ino);
		free(ino);
		return r;
	}

	/* directory */
	if (sqfs_dir_writer_begin(c->dw, 0)) return fail(-1, "dir begin %s", n->path);
	size_t nsub = 0;
	for (size_t i = 0; i < n->nkids; i++) {
		node *k = n->kids[i];
		sqfs_u16 mode = (sqfs_u16)(k->kind == 'd' ? S_IFDIR : k->kind == 'l' ? S_IFLNK : S_IFREG);
		if (k->kind == 'd') nsub++;
		if (sqfs_dir_writer_add_entry(c->dw, k->name, k->inum, k->iref, mode))
			return fail(-1, "dir entry %s", k->path);
	}
	if (sqfs_dir_writer_end(c->dw)) return fail(-1, "dir end %s", n->path);

	sqfs_u32 parent_ino = parent ? parent->inum : n->inum;
	sqfs_inode_generic_t *ino = sqfs_dir_writer_create_inode(c->dw, nsub + 2, 0xFFFFFFFFu, parent_ino);
	if (!ino) return fail(-1, "out of memory (dir inode)");
	if (fill_base(c, n, ino, 0)) { free(ino); return -1; }
	ino->base.mode = (sqfs_u16)(S_IFDIR | (n->st.st_mode & 07777));
	int r = emit_inode(c, n, ino);
	free(ino);
	return r;
}

static SQFS_COMPRESSOR comp_from_name(const char *name, sqfs_u16 *flags) {
	*flags = 0;
	if (!name || !*name || !strcmp(name, "zstd")) return SQFS_COMP_ZSTD;
	if (!strcmp(name, "xz")) return SQFS_COMP_XZ;
	if (!strcmp(name, "gzip")) return SQFS_COMP_GZIP;
	return (SQFS_COMPRESSOR)0;
}

static void ctx_destroy(pack_ctx *c) {
	if (c->proc) sqfs_destroy(c->proc);
	if (c->dw) sqfs_destroy(c->dw);
	if (c->dm) sqfs_destroy(c->dm);
	if (c->im) sqfs_destroy(c->im);
	if (c->frags) sqfs_destroy(c->frags);
	if (c->bw) sqfs_destroy(c->bw);
	if (c->ids) sqfs_destroy(c->ids);
	if (c->cmp) sqfs_destroy(c->cmp);
	if (c->file) sqfs_destroy(c->file);
}

int hpm_squash_pack(const char *src_dir, const char *out_image, const char *comp, int level) {
	struct stat sst;
	if (!src_dir || !out_image) return fail(-1, "pack: missing argument");
	if (stat(src_dir, &sst) != 0 || !S_ISDIR(sst.st_mode))
		return fail(-1, "pack: %s is not a directory", src_dir);

	sqfs_u16 cflags;
	if (comp && !strcmp(comp, "lz4"))
		return fail(-1, "pack: lz4 is read-only — libsquashfs 1.2.0 writes non-standard lz4 metadata "
		                "blocks that squashfs-tools rejects. Use zstd (default), xz or gzip.");
	SQFS_COMPRESSOR cid = comp_from_name(comp, &cflags);
	if (!cid) return fail(-1, "pack: unknown compressor '%s' (zstd|xz|gzip)", comp);

	int err = 0;
	node *root = scan(src_dir, "", &err);
	if (err || !root) return err ? err : fail(-1, "pack: cannot read %s", src_dir);

	pack_ctx c;
	memset(&c, 0, sizeof c);
	int rc = -1;

	long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
	unsigned workers = ncpu < 1 ? 1 : ncpu > 8 ? 8 : (unsigned)ncpu;

	c.file = sqfs_open_file(out_image, SQFS_FILE_OPEN_OVERWRITE);
	if (!c.file) { rc = fail(-1, "pack: cannot create %s: %s", out_image, strerror(errno)); goto out; }

	sqfs_compressor_config_t cfg;
	if (sqfs_compressor_config_init(&cfg, cid, HPM_BLOCK_SIZE, cflags)) {
		rc = fail(-1, "pack: compressor '%s' is not available in this build", comp ? comp : "zstd");
		goto out;
	}
	if (level > 0 && (cid == SQFS_COMP_ZSTD || cid == SQFS_COMP_XZ || cid == SQFS_COMP_GZIP))
		cfg.level = (sqfs_u32)level;
	if (sqfs_compressor_create(&cfg, &c.cmp)) { rc = fail(-1, "pack: cannot create compressor"); goto out; }

	if (sqfs_super_init(&c.super, HPM_BLOCK_SIZE, (sqfs_u32)time(NULL), cid)) {
		rc = fail(-1, "pack: super block init failed");
		goto out;
	}
	if (sqfs_super_write(&c.super, c.file)) { rc = fail(-1, "pack: cannot reserve super block"); goto out; }
	{
		int o = c.cmp->write_options(c.cmp, c.file);
		if (o < 0) { rc = fail(-1, "pack: cannot write compressor options"); goto out; }
		if (o > 0) c.super.flags |= SQFS_FLAG_COMPRESSOR_OPTIONS;
	}

	c.ids = sqfs_id_table_create(0);
	c.bw = sqfs_block_writer_create(c.file, 4096, 0);
	c.frags = sqfs_frag_table_create(0);
	if (!c.ids || !c.bw || !c.frags) { rc = fail(-1, "pack: out of memory"); goto out; }

	sqfs_block_processor_desc_t desc;
	memset(&desc, 0, sizeof desc);
	desc.size = sizeof desc;
	desc.max_block_size = HPM_BLOCK_SIZE;
	desc.num_workers = workers;
	desc.max_backlog = workers * 10;
	desc.cmp = c.cmp;
	desc.wr = c.bw;
	desc.tbl = c.frags;
	if (sqfs_block_processor_create_ex(&desc, &c.proc)) { rc = fail(-1, "pack: cannot create block processor"); goto out; }

	number_nodes(&c, root);
	if (add_files(&c, root)) { rc = -1; goto out; }
	if (sqfs_block_processor_finish(c.proc)) { rc = fail(-1, "pack: compressing data blocks failed"); goto out; }

	c.super.inode_table_start = c.file->get_size(c.file);
	c.im = sqfs_meta_writer_create(c.file, c.cmp, 0);
	c.dm = sqfs_meta_writer_create(c.file, c.cmp, SQFS_META_WRITER_KEEP_IN_MEMORY);
	c.dw = c.dm ? sqfs_dir_writer_create(c.dm, 0) : NULL;
	if (!c.im || !c.dm || !c.dw) { rc = fail(-1, "pack: out of memory"); goto out; }

	if (write_tree(&c, root, NULL)) { rc = -1; goto out; }
	if (sqfs_meta_writer_flush(c.im)) { rc = fail(-1, "pack: writing inode table failed"); goto out; }

	if (sqfs_meta_writer_flush(c.dm)) { rc = fail(-1, "pack: flushing directory table failed"); goto out; }
	c.super.directory_table_start = c.file->get_size(c.file);
	if (sqfs_meta_write_write_to_file(c.dm)) { rc = fail(-1, "pack: writing directory table failed"); goto out; }

	c.super.root_inode_ref = root->iref;
	c.super.inode_count = c.inode_count;

	if (sqfs_frag_table_write(c.frags, c.file, &c.super, c.cmp)) { rc = fail(-1, "pack: writing fragment table failed"); goto out; }
	if (sqfs_id_table_write(c.ids, c.file, &c.super, c.cmp)) { rc = fail(-1, "pack: writing id table failed"); goto out; }

	c.super.bytes_used = c.file->get_size(c.file);
	{
		sqfs_u64 padded = (c.super.bytes_used + 4095) & ~(sqfs_u64)4095;
		if (padded != c.super.bytes_used && c.file->truncate(c.file, padded)) {
			rc = fail(-1, "pack: cannot pad image");
			goto out;
		}
	}
	if (sqfs_super_write(&c.super, c.file)) { rc = fail(-1, "pack: cannot write super block"); goto out; }
	rc = 0;

out:
	ctx_destroy(&c);
	node_free(root);
	if (rc != 0) unlink(out_image);
	return rc;
}

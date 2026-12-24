CC      ?= gcc
AR      ?= ar
OUT     := build
WREN    := third_party/wren/src
LIBDIR  := $(shell $(CC) -print-multiarch 2>/dev/null | sed 's|^|/usr/lib/|')
FUSE_CF := $(shell pkg-config --cflags fuse3 2>/dev/null)

CFLAGS  ?= -O2
CFLAGS  += -std=gnu11 -fPIC -fno-semantic-interposition -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64
CFLAGS  += -fstack-protector-strong -Wformat -Wformat-security
WRENF   := -DWREN_OPT_META=0 -DWREN_OPT_RANDOM=0 -w -I$(WREN)/include -I$(WREN)/vm -I$(WREN)/optional

# Static archives taken from the distro -dev packages, in link order.
# libsquashfuse_ll.a already contains every object of libsquashfuse.a.
STATIC_LIBS := libsquashfs.a libsquashfuse_ll.a libfuse3.a libarchive.a libnettle.a libacl.a libattr.a libbz2.a libzstd.a liblz4.a liblzma.a libz.a liblzo2.a

WREN_OBJS := $(patsubst $(WREN)/vm/%.c,$(OUT)/wren_%.o,$(wildcard $(WREN)/vm/*.c))
OWN_OBJS  := $(OUT)/hpm_archive.o $(OUT)/hpm_error.o $(OUT)/hpm_squash_pack.o $(OUT)/hpm_squash_fuse.o $(OUT)/hpm_wren.o

all: $(OUT)/libhpm_native.a $(OUT)/link-flags.txt

$(OUT):
	mkdir -p $(OUT)

$(OUT)/wren_%.o: $(WREN)/vm/%.c | $(OUT)
	$(CC) $(CFLAGS) $(WRENF) -c $< -o $@

$(OUT)/hpm_error.o: hpm_error.c hpm_native.h | $(OUT)
	$(CC) $(CFLAGS) -Wall -Wextra -Wno-unused-parameter -c $< -o $@

$(OUT)/hpm_archive.o: hpm_archive.c hpm_native.h | $(OUT)
	$(CC) $(CFLAGS) -Wall -Wextra -Wno-unused-parameter -c $< -o $@

$(OUT)/hpm_squash_pack.o: hpm_squash_pack.c hpm_native.h | $(OUT)
	$(CC) $(CFLAGS) -Wall -Wextra -Wno-unused-parameter -c $< -o $@

$(OUT)/hpm_squash_fuse.o: hpm_squash_fuse.c hpm_native.h | $(OUT)
	$(CC) $(CFLAGS) $(FUSE_CF) -Wall -Wextra -Wno-unused-parameter -c $< -o $@

$(OUT)/hpm_wren.o: hpm_wren.c hpm_native.h | $(OUT)
	$(CC) $(CFLAGS) -I$(WREN)/include -I$(WREN)/vm -DWREN_OPT_META=0 -DWREN_OPT_RANDOM=0 -Wall -Wextra -Wno-unused-parameter -c $< -o $@

$(OUT)/libhpm_core.a: $(OWN_OBJS) $(WREN_OBJS)
	rm -f $@ && $(AR) rcs $@ $^

# Merge everything into a single archive so H# only needs `-lhpm_native`.
$(OUT)/libhpm_native.a: $(OUT)/libhpm_core.a
	@for l in $(STATIC_LIBS); do \
	  test -f $(LIBDIR)/$$l || { echo "missing $(LIBDIR)/$$l — install the matching -dev package (see header)"; exit 1; }; \
	done
	( echo "create $@"; echo "addlib $(OUT)/libhpm_core.a"; \
	  for l in $(STATIC_LIBS); do echo "addlib $(LIBDIR)/$$l"; done; \
	  echo "save"; echo "end" ) | $(AR) -M
	ranlib $@

# System libraries that cannot be static-merged (glibc itself is linked static by H#).
$(OUT)/link-flags.txt: | $(OUT)
	echo "-lpthread -ldl -lrt -lm" > $@

check: $(OUT)/libhpm_native.a
	CC="$(CC)" LIBDIR="$(LIBDIR)" sh tests/run.sh

clean:
	rm -rf $(OUT)

.PHONY: all check clean

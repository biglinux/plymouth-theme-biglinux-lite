PKG        := ply-splash-graphics ply-splash-core
PKG_CONFIG ?= pkg-config
CFLAGS     ?= -O2
PLUGINDIR  ?= $(shell $(PKG_CONFIG) --variable=pluginsdir ply-splash-core)
THEMEDIR   ?= /usr/share/plymouth/themes/biglinux-lite
UNITDIR    ?= /usr/lib/systemd/system
LIBEXECDIR ?= /usr/lib/biglinux-lite

WARN       := -Wall -Wextra
MODULE     := build/biglinux-lite.so

all: $(MODULE)

$(MODULE): src/plugin.c src/render.c src/render.h src/logo_data.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -D_GNU_SOURCE -fPIC -shared -fvisibility=hidden \
		$$($(PKG_CONFIG) --cflags $(PKG)) src/plugin.c src/render.c \
		-o $@ $(LDFLAGS) $$($(PKG_CONFIG) --libs $(PKG)) -lm

# Renders the splash without Plymouth, for design work and benchmarking
build/preview: tools/preview.c src/render.c src/render.h src/logo_data.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(WARN) tools/preview.c src/render.c -o $@ -lm

preview: build/preview
	./build/preview 1920 1080 | ffmpeg -v error -y -f rawvideo -pix_fmt bgra -s 1920x1080 \
		-r 30 -i - -pix_fmt yuv420p build/preview.mp4

bench: build/preview
	./build/preview 1920 1080 --bench
	./build/preview 1366 768 --bench

logo:
	python3 tools/gen_logo.py

install: $(MODULE)
	install -Dm755 $(MODULE) $(DESTDIR)$(PLUGINDIR)/biglinux-lite.so
	install -Dm644 biglinux-lite.plymouth $(DESTDIR)$(THEMEDIR)/biglinux-lite.plymouth
	install -Dm755 system/show-log $(DESTDIR)$(LIBEXECDIR)/show-log
	install -Dm644 system/biglinux-lite-show-log.service \
		$(DESTDIR)$(UNITDIR)/biglinux-lite-show-log.service

clean:
	rm -rf build

.PHONY: all preview bench logo install clean

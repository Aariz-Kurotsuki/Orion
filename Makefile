VERSION := 0.5.0
CC ?= cc
PKG_CONFIG ?= pkg-config

WARN := -Wall -Wextra -Wshadow -Wformat=2 -Wstrict-prototypes \
        -Wmissing-prototypes -Wpointer-arith -Wcast-qual -Wwrite-strings -Wundef
CFLAGS ?= -O2 -g
ALL_CFLAGS := -Isrc -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 \
              -DMON_VERSION=\"$(VERSION)\" $(if $(filter -O%,$(CFLAGS)),,$(CFLAGS)) \
              -std=c99 -pthread $(WARN)
ifneq ($(filter -O%,$(CFLAGS)),)
ALL_CFLAGS += $(CFLAGS)
endif

CORE_SRC := src/core/monitor.c src/core/util.c src/core/json.c \
            src/core/report.c src/core/status.c src/core/mesh.c
CORE_HDR := $(wildcard src/core/*.h)
GTK_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-3.0 2>/dev/null)
GTK_LIBS := $(shell $(PKG_CONFIG) --libs gtk+-3.0 2>/dev/null)
X11_LIBS := $(shell $(PKG_CONFIG) --libs x11 2>/dev/null)
HAVE_GTK := $(shell $(PKG_CONFIG) --exists gtk+-3.0 2>/dev/null && echo 1)

ifneq ($(HAVE_GTK),)
UI_SRC := src/ui/monitor_ui.c
UI_CFLAGS := $(GTK_CFLAGS)
UI_LIBS := $(GTK_LIBS) $(X11_LIBS) -lm
else
UI_SRC := src/ui/monitor_ui_stub.c
UI_CFLAGS :=
UI_LIBS :=
endif

all: atlas-monitor

atlas-monitor: $(CORE_SRC) $(UI_SRC) src/main.c $(CORE_HDR) src/ui/monitor_ui.h
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) -o $@ src/main.c $(CORE_SRC) $(UI_SRC) $(UI_LIBS) -pthread

tests/test_core: tests/test_core.c $(CORE_SRC) $(CORE_HDR)
	$(CC) $(ALL_CFLAGS) -Wno-format-truncation -o $@ tests/test_core.c $(CORE_SRC)

test: tests/test_core
	./tests/test_core

run: atlas-monitor
	./atlas-monitor --ui

install: atlas-monitor
	install -Dm755 atlas-monitor $(DESTDIR)/usr/local/bin/atlas-monitor
	install -Dm644 data/atlas-monitor.desktop $(DESTDIR)/usr/local/share/applications/atlas-monitor.desktop
	install -Dm644 data/atlas-monitor.svg $(DESTDIR)/usr/local/share/icons/hicolor/scalable/apps/atlas-monitor.svg

uninstall:
	rm -f $(DESTDIR)/usr/local/bin/atlas-monitor \
	      $(DESTDIR)/usr/local/share/applications/atlas-monitor.desktop \
	      $(DESTDIR)/usr/local/share/icons/hicolor/scalable/apps/atlas-monitor.svg

clean:
	rm -f atlas-monitor tests/test_core

.PHONY: all test run install uninstall clean

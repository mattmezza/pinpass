CC ?= cc
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
DATADIR ?= $(PREFIX)/share/pinpass
PKG_CONFIG ?= pkg-config
VERSION ?= 0.1.2
JOBS ?= 4

PACKAGES = x11 xext xrandr freetype2 harfbuzz fontconfig xkbcommon
OBJECTS = $(addprefix build/,$(addsuffix .o,main config assuan x11 ui assets))
CUI = build/cui-build
CUI_LIBS = $(addprefix $(CUI)/libcui,_software.a _text.a .a _bidi.a)
WARNINGS = -std=c11 -Wall -Wextra -Wpedantic
CFLAGS ?= -O2
CPPFLAGS += -D_GNU_SOURCE -Ibuild/cui/include $(shell $(PKG_CONFIG) --cflags $(PACKAGES))

ifeq ($(STATIC),1)
LDLIBS += $(shell $(PKG_CONFIG) --static --libs $(PACKAGES)) -lm -lstdc++
LDFLAGS += -static
else
LDLIBS += $(shell $(PKG_CONFIG) --libs $(PACKAGES)) -lm
endif

.PHONY: all clean check install release FORCE

ifneq ($(filter clean,$(MAKECMDGOALS)),)
.NOTPARALLEL:
endif

all: build/pinpass

build/pinpass: $(OBJECTS) $(CUI_LIBS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(CUI_LIBS) $(LDLIBS)

build/%.o: src/%.c Makefile | build/cui/.ready
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -MMD -MP -c $< -o $@

build/main.o build/assuan.o: build/version.h

build/version.h: FORCE | build
	@printf '#define PINPASS_VERSION "%s"\n' "$(VERSION)" > $@.tmp
	@cmp -s $@.tmp $@ || mv $@.tmp $@
	@rm $@.tmp -f

build/assets.o: src/assets.S config.ini $(wildcard assets/*.ttf assets/*.svg) | build
	$(CC) -c $< -o $@

build:
	mkdir -p $@

build/cui/.ready: tools/fetch-cui.sh | build
	sh tools/fetch-cui.sh build/cui.tar.gz build/cui
	touch $@

$(CUI_LIBS) &: build/cui/.ready
	cmake -S build/cui -B $(CUI) -G Ninja -DCMAKE_BUILD_TYPE=Release
	cmake --build $(CUI) --target cui_software --parallel $(JOBS)

install: build/pinpass
	install -d "$(DESTDIR)$(BINDIR)" "$(DESTDIR)$(DATADIR)/licenses"
	install -m 755 build/pinpass "$(DESTDIR)$(BINDIR)/pinpass"
	install -m 644 config.ini "$(DESTDIR)$(DATADIR)/"
	install -m 644 LICENSE assets/*.txt "$(DESTDIR)$(DATADIR)/licenses/"

check: build/pinpass
	xvfb-run -a -s '-screen 0 1024x768x24 -noreset' python3 tests/integration.py build/pinpass

release: export name := $(name)
release:
	@sh tools/release.sh

clean:
	rm -r build -f

-include $(OBJECTS:.o=.d)

MAKEFLAGS += -rR
.SUFFIXES:

CC      ?= cc
PREFIX  ?= /usr
CFLAGS  ?= -O2 -pipe
LDFLAGS ?=

override CFLAGS  += -Wall -Wextra -std=gnu11
override LDLIBS  := -lXcomposite -lXdamage -lXfixes -lXrender -lXext -lX11 -lm

.PHONY: all
all: deskzoom

deskzoom: deskzoom.c GNUmakefile
	$(CC) $(CFLAGS) deskzoom.c -o $@ $(LDFLAGS) $(LDLIBS)

.PHONY: install
install: deskzoom
	install -d "$(DESTDIR)$(PREFIX)/bin"
	install -m 755 deskzoom "$(DESTDIR)$(PREFIX)/bin/"

.PHONY: clean
clean:
	rm -f deskzoom

CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror
PREFIX ?= /usr/local

all: aw87319

aw87319: aw87319.c
	$(CC) $(CFLAGS) -o $@ $<

install: aw87319
	install -Dm755 aw87319 $(DESTDIR)$(PREFIX)/bin/aw87319

clean:
	rm -f aw87319

.PHONY: all install clean

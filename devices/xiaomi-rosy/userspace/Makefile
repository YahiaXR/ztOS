CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror
PREFIX ?= /usr/local

# Optional upstream linux-msm versions for `make modem-deps` if AUR packages
# (qrtr-git, rmtfs-git) are not installed on the target rootfs.
QRTR_VER  := 1.2
QRTR_SHA  := 7a82bf80246fe71287b13c66c0466208822e8337fcd4aaf302eee6c5fcb48a52
RMTFS_VER := 1.3
RMTFS_SHA := 4b6c398806a1046e2256a685d592833de0f37b7245b8adc4797e1791f0e117ee
SRC_CACHE := .upstream-src

all: aw87319 ztos-torch ztos-charger

aw87319: aw87319.c
	$(CC) $(CFLAGS) -o $@ $<

ztos-torch: ztos-torch.c
	$(CC) $(CFLAGS) -Wno-unused-result -o $@ $<

ztos-charger: ztos-charger.c
	$(CC) $(CFLAGS) -Wno-unused-result -o $@ $<

install: all
	install -Dm755 aw87319 $(DESTDIR)$(PREFIX)/bin/aw87319
	install -Dm4755 ztos-torch $(DESTDIR)$(PREFIX)/bin/ztos-torch
	install -Dm755 ztos-charger $(DESTDIR)$(PREFIX)/bin/ztos-charger

modem-deps:
	mkdir -p $(SRC_CACHE)
	curl -fsSL -o $(SRC_CACHE)/qrtr-$(QRTR_VER).tar.gz \
		https://github.com/linux-msm/qrtr/releases/download/v$(QRTR_VER)/qrtr-$(QRTR_VER).tar.gz
	echo "$(QRTR_SHA)  $(SRC_CACHE)/qrtr-$(QRTR_VER).tar.gz" | sha256sum -c -
	curl -fsSL -o $(SRC_CACHE)/rmtfs-$(RMTFS_VER).tar.gz \
		https://github.com/linux-msm/rmtfs/releases/download/v$(RMTFS_VER)/rmtfs-$(RMTFS_VER).tar.gz
	echo "$(RMTFS_SHA)  $(SRC_CACHE)/rmtfs-$(RMTFS_VER).tar.gz" | sha256sum -c -
	tar -xzf $(SRC_CACHE)/qrtr-$(QRTR_VER).tar.gz -C $(SRC_CACHE)
	$(MAKE) -C $(SRC_CACHE)/qrtr-$(QRTR_VER) prefix=$(PREFIX) install DESTDIR=$(DESTDIR)
	tar -xzf $(SRC_CACHE)/rmtfs-$(RMTFS_VER).tar.gz -C $(SRC_CACHE)
	$(MAKE) -C $(SRC_CACHE)/rmtfs-$(RMTFS_VER) prefix=$(PREFIX) install DESTDIR=$(DESTDIR)

clean:
	rm -rf aw87319 ztos-torch ztos-charger $(SRC_CACHE)

.PHONY: all install modem-deps clean

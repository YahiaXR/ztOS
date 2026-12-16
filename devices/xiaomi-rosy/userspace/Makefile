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
QRTR_DIR  := $(SRC_CACHE)/qrtr-$(QRTR_VER)
RMTFS_DIR := $(SRC_CACHE)/rmtfs-$(RMTFS_VER)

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
		https://github.com/linux-msm/qrtr/archive/refs/tags/v$(QRTR_VER).tar.gz
	echo "$(QRTR_SHA)  $(SRC_CACHE)/qrtr-$(QRTR_VER).tar.gz" | sha256sum -c -
	curl -fsSL -o $(SRC_CACHE)/rmtfs-$(RMTFS_VER).tar.gz \
		https://github.com/linux-msm/rmtfs/archive/refs/tags/v$(RMTFS_VER).tar.gz
	echo "$(RMTFS_SHA)  $(SRC_CACHE)/rmtfs-$(RMTFS_VER).tar.gz" | sha256sum -c -
	tar -xzf $(SRC_CACHE)/qrtr-$(QRTR_VER).tar.gz -C $(SRC_CACHE)
	tar -xzf $(SRC_CACHE)/rmtfs-$(RMTFS_VER).tar.gz -C $(SRC_CACHE)
	$(CC) -O2 -Wall -fPIC -shared -Wl,-soname,libqrtr.so.1 -I$(QRTR_DIR)/include \
		-o $(SRC_CACHE)/libqrtr.so.1 $(QRTR_DIR)/lib/logging.c $(QRTR_DIR)/lib/qmi.c $(QRTR_DIR)/lib/qrtr.c
	$(CC) -O2 -Wall -I$(QRTR_DIR)/include -o $(SRC_CACHE)/qrtr-lookup \
		$(QRTR_DIR)/src/lookup.c $(SRC_CACHE)/libqrtr.so.1
	$(CC) -O2 -Wall -I$(QRTR_DIR)/include -o $(SRC_CACHE)/rmtfs \
		$(addprefix $(RMTFS_DIR)/,qmi_rmtfs.c rmtfs.c rproc.c sharedmem.c storage.c util.c) \
		$(SRC_CACHE)/libqrtr.so.1 -ludev -lpthread
	install -Dm755 $(SRC_CACHE)/libqrtr.so.1 $(DESTDIR)$(PREFIX)/lib/libqrtr.so.1
	ln -sf libqrtr.so.1 $(DESTDIR)$(PREFIX)/lib/libqrtr.so
	install -Dm755 $(SRC_CACHE)/qrtr-lookup $(DESTDIR)$(PREFIX)/bin/qrtr-lookup
	install -Dm755 $(SRC_CACHE)/rmtfs $(DESTDIR)$(PREFIX)/bin/rmtfs
	if [ -z "$(DESTDIR)" ] && command -v ldconfig >/dev/null 2>&1; then ldconfig; fi

clean:
	rm -rf aw87319 ztos-torch ztos-charger $(SRC_CACHE)

.PHONY: all install modem-deps clean

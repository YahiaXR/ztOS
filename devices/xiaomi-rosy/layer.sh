# The Xiaomi Redmi 5 (rosy) device layer, run by the installer inside the
# build namespace after the GSI part, with $R (the root), $DEVSRC (this
# folder: vendor/, overlay/, userspace/, packages.txt), $DEVROOT (the
# device repository), $SRC (the ztmetro source tree), step and ch (run in
# the root).
D=$DEVSRC

step "adding the Xiaomi Redmi 5 (rosy) device layer"

install -d "$R/vendor/ztos"
cp -a "$D/vendor/ztos/." "$R/vendor/ztos/"
chown -R 0:0 "$R/vendor"

cp -a "$D/overlay/." "$R/"
chmod 755 \
	"$R/usr/local/bin/ztos-camera-setup" \
	"$R/usr/local/sbin/ztos-fastcharge" \
	"$R/usr/local/sbin/ztoscorenetworking-modem"

# Build the AW87319 speaker amplifier control binary inside the target root.
rm -rf "$R/tmp/aw87319-build"
install -d "$R/tmp/aw87319-build"
cp -a "$D/userspace/." "$R/tmp/aw87319-build/"
ch sh -c 'make -C /tmp/aw87319-build aw87319 && make -C /tmp/aw87319-build install PREFIX=/usr/local'
rm -rf "$R/tmp/aw87319-build"

# Replace the default Exynos modem daemon with the ModemManager + Q6Voice
# daemon for Qualcomm MSM8953 when building from the ztmetro tree.
if [ -n "${SRC:-}" ] && [ -f "$SRC/ztmetro/modemd/ztoscorenetworkingd-mm.c" ]; then
	rm -rf "$R/tmp/modemd-build"
	install -d "$R/tmp/modemd-build"
	cp "$SRC/ztmetro/modemd/ztoscorenetworkingd-mm.c" "$R/tmp/modemd-build/"
	ch sh -c 'cc -O2 -std=c11 -Wall -Wno-unused-parameter $(pkg-config --cflags mm-glib gio-2.0 alsa) -o /usr/local/sbin/ztoscorenetworkingd /tmp/modemd-build/ztoscorenetworkingd-mm.c $(pkg-config --libs mm-glib gio-2.0 alsa)'
	chmod 755 "$R/usr/local/sbin/ztoscorenetworkingd"
	rm -rf "$R/tmp/modemd-build"
fi

DEVICE_UNITS="rmtfs aw87319 zrn-bluetooth bluetooth ztos-fastcharge ztos-gpu-tuning ztoscorenetworking-modem ztoscorenetworking"

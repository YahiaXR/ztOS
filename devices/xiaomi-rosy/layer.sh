# The Xiaomi Redmi 5 (rosy) device layer, run by the installer inside the
# build namespace after the GSI part, with $R (the root), $DEVSRC (this
# folder: vendor/, overlay/, userspace/, kernel/, packages.txt), $DEVROOT
# (the device repository), $SRC (the ztmetro source tree), step and ch
# (run in the root).
D=$DEVSRC

step "adding the Xiaomi Redmi 5 (rosy) device layer"

install -d "$R/vendor/ztos"
cp -a "$D/vendor/ztos/." "$R/vendor/ztos/"
chown -R 0:0 "$R/vendor"

cp -a "$D/overlay/." "$R/"
chmod 755 \
	"$R/usr/bin/msm-firmware-loader.sh" \
	"$R/usr/bin/msm-firmware-loader-unpack.sh" \
	"$R/usr/local/bin/wifi-nonht.sh" \
	"$R/usr/local/bin/nmcli" \
	"$R/usr/local/bin/ztos-bt-agent" \
	"$R/usr/local/bin/ztos-camera-setup" \
	"$R/usr/local/bin/ztmetro-session" \
	"$R/usr/local/sbin/ztos-fastcharge" \
	"$R/usr/local/sbin/ztos-memory-policy" \
	"$R/usr/local/sbin/ztoscorenetworking-modem" \
	"$R/etc/systemd/system-generators/ztos-charger-generator"

# wcn36xx hangs under 802.11n HT aggregation on 7.1.3-msm8953; wifi-nonht owns wpa_supplicant.
ln -sf /dev/null "$R/etc/systemd/system/wpa_supplicant.service"

# Build AW87319 speaker amp, PMI8950 torch controller, and offline charger UI inside the target root.
rm -rf "$R/tmp/rosy-userspace-build"
install -d "$R/tmp/rosy-userspace-build"
cp -a "$D/userspace/." "$R/tmp/rosy-userspace-build/"
ch sh -c 'make -j1 -C /tmp/rosy-userspace-build && make -C /tmp/rosy-userspace-build install PREFIX=/usr/local'
rm -rf "$R/tmp/rosy-userspace-build"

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

DEVICE_UNITS="msm-firmware-loader msm-firmware-loader-unpack rmtfs wifi-nonht aw87319 zrn-bluetooth bluetooth ztos-bt-agent zrn-flash zrn-camera ztos-fastcharge ztos-gpu-tuning ztos-memory-policy ztoscorenetworking-modem ztoscorenetworking"

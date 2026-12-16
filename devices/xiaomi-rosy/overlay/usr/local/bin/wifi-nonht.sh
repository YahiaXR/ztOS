#!/bin/sh
# Wi-Fi for wcn36xx: HT (802.11n) must stay disabled, it drops ~80% of unicast frames.
for i in $(seq 1 60); do
    IFACE=$(ls /sys/class/net | grep -m1 '^wlan')
    [ -n "$IFACE" ] && break
    sleep 1
done
[ -n "$IFACE" ] || exit 1
rfkill unblock wifi
ip link set "$IFACE" up
iw dev "$IFACE" set power_save off
exec /usr/bin/wpa_supplicant -i "$IFACE" -c /etc/wpa_supplicant/ztos-nonht.conf

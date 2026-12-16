# Xiaomi Redmi 5 (xiaomi-rosy)

Qualcomm Snapdragon 450 (`msm8953`), Adreno 506, `720×1440` IPS LCD, Sony `IMX486`
rear + `OV5675` front cameras. Built on top of postmarketOS's generic `msm8953`
port (`device-qcom-msm8953` + `linux-postmarketos-qcom-msm8953` `7.1.3-msm8953`),
booted through `lk2nd-msm8953`.

## Booting & Installation

`lk2nd` (`lk2nd-msm8953`) sits on `boot` and chain-loads the ext2 boot partition
inside `userdata` via `extlinux.conf`. On a stock phone, unlock the bootloader,
build the GSI + `xiaomi-rosy` image with `ztConflo` (`--registry` and
`--ztos-src` pointing at this repository's `port/xiaomi-rosy` branch), then
flash `lk2nd` once and `rootfs.img` to `userdata`:

```sh
fastboot flash boot lk2nd.img
fastboot -S 256M flash userdata rootfs.img
fastboot reboot
```

For the full step-by-step build, flashing, first-boot SSH, userspace helper
compilation, kernel rear-camera patch instructions, and troubleshooting table,
see [`../../docs/devices/xiaomi-rosy/device.json`](../../docs/devices/xiaomi-rosy/device.json).

## What works

- **Display, GPU & Smooth Scrolling:** `720×1440` DSI panel (`1.67×` ztMETRO scale),
  backlight control, Adreno 506 OpenGL ES 3.1 via Mesa `freedreno` (threaded QSG,
  QML disk cache, `320 MHz` min GPU devfreq floor, `zrnperfd` touch/heavy-app boost,
  frame-synchronized touch resampling and pixel-snapped scroll offsets in `zrnmetrocore.c`).
- **Touch, keys, vibration, flash & LED:** FocalTech `ft5x06` touchscreen (`SLOP 5`),
  power and volume keys, SPMI haptics (`spmi_haptics`), white notification LED
  (`white:indicator`), and rear flash torch via PMI8950 SPMI (`userspace/ztos-torch.c`
  + `zrn-flash.service`).
- **Power & offline charging:** `qcom-battery` fuel gauge, `qcom-smbchg-usb` fast
  charging up to 2.0 A on DCP/CDP (`ztos-fastcharge`), `s2idle` suspend, `lz4`/`lzo-rle`
  `1.5 GiB` zram + VM sysctl tuning (`99-ztos-perf.conf`, `ztos-memory-policy`), and
  framebuffer offline charging UI (`userspace/ztos-charger.c` + `ztos-charger-generator`).
- **Connectivity:** Qualcomm firmware loader (`msm-firmware-loader.sh` for `modem`,
  `dsp`, and `persist` partitions), `WCN3620` Wi-Fi with 802.11n HT disabled to avoid
  `wcn36xx` TX hangs (`WCNSS_qcom_cfg.ini` + `wifi-nonht.service` + `nmcli` wrapper),
  Bluetooth (`zrn-bluetooth`, `bluetooth.service.d`, `ztos-bt-agent`, WirePlumber
  A2DP/HFP AG), and USB networking (`ssh alarm@172.16.42.1`).
- **Audio:** ALSA UCM2 routing (`Xiaomi/rosy/HiFi.conf`) for Earpiece, Speaker,
  Headphones (3.5 mm jack), and Microphones, plus userspace AW87319 external
  speaker amplifier driver (`userspace/aw87319.c` + `aw87319.service`).
- **Modem:** SIM provisioning over QMI/QRTR (`ztoscorenetworking-modem`), ModemManager
  integration, SMS, and voice calls with `hw:0,4` Q6Voice DSP audio routing
  (`ztmetro/modemd/ztoscorenetworkingd-mm.c`).
- **Cameras:** Front `OV5675` (`5 MP`) out of the box and rear Sony `IMX486` (`12 MP`)
  with `dw9714` VCM autofocus when applying `kernel/0001-xiaomi-rosy-rear-imx486-and-aw87319.patch`
  and `kernel/imx486.c` (`ztos-camera-setup` + `zrn-camera.service` + `ztmetro/camera/camss-isp.h`).

Waydroid is disabled (`binder = "none"` in `device.toml` and `manifest.toml`) because
`linux-postmarketos-qcom-msm8953` does not enable `CONFIG_ANDROID_BINDERFS`.

## Where the overlay, kernel, and driver files come from

| Files | Purpose | Licence |
|---|---|---|
| `kernel/imx486.c`, `kernel/0001-xiaomi-rosy-rear-imx486-and-aw87319.patch` | Rear Sony `IMX486` 12 MP sensor driver + `sdm450-xiaomi-rosy.dts` `pm8953_l2`/CSI/AW87319 nodes | GPL-2.0 |
| `usr/bin/msm-firmware-loader*.sh`, `usr/lib/systemd/system/msm-firmware-loader*.service`, `etc/systemd/system/rmtfs.service` | Runtime Qualcomm firmware loader from `modem`/`dsp`/`persist` partitions + `rmtfs` daemon | MIT |
| `usr/lib/firmware/wlan/prima/WCNSS_qcom_cfg.ini`, `usr/local/bin/wifi-nonht.sh`, `usr/local/bin/nmcli`, `etc/systemd/system/wifi-nonht.service`, `etc/systemd/network/20-wlan.network`, `etc/wpa_supplicant/ztos-nonht.conf` | `wcn36xx` non-HT stability fix (`wifi-nonht`) with `nmcli` `wpa_cli` compatibility wrapper | GPL-2.0-or-later |
| `etc/bluetooth/main.conf`, `etc/systemd/system/bluetooth.service.d/override.conf`, `etc/systemd/system/zrn-bluetooth.service`, `etc/systemd/system/ztos-bt-agent.service`, `usr/local/bin/ztos-bt-agent` | `btqcomsmd` / WCN3620 Bluetooth controller bring-up and auto-accept pairing agent | GPL-2.0-or-later |
| `userspace/aw87319.c`, `userspace/ztos-torch.c`, `userspace/ztos-charger.c`, `userspace/Makefile`, `etc/systemd/system/aw87319.service`, `etc/systemd/system/zrn-flash.service`, `etc/systemd/system/ztos-charger*`, `etc/systemd/system-generators/ztos-charger-generator` | Userspace controllers for the AW87319 amp, PMI8950 SPMI rear torch, and offline charging UI | GPL-2.0-or-later |
| `usr/share/alsa/ucm2/` (`conf.d/xiaomi-rosy`, `Xiaomi/rosy`, `codecs/msm8953-wcd`) | ALSA UCM2 mixer sequences for `msm8953-wcd` + AW87319 Speaker/Earpiece/Headphones/Mic routing | BSD-3-Clause |
| `etc/wireplumber/wireplumber.conf.d/*.conf` | S16LE 48 kHz QDSP6 buffering (`1024×4`), ALSA suspend guard, and WCN3620 Bluetooth codecs/profiles | |
| `usr/local/sbin/ztoscorenetworking-modem`, `etc/systemd/system/ztoscorenetworking*.service`, `etc/polkit-1/rules.d/50-ztos-modemmanager.rules` | QRTR/QMI SIM provisioning, ModemManager activation, and `ztoscorenetworkingd-mm` Q6Voice call routing | GPL-2.0-or-later |
| `usr/local/bin/ztos-camera-setup`, `etc/systemd/system/zrn-camera.service`, `etc/udev/rules.d/99-ztos-cam-vcm.rules` | CAMSS CSI/ISPIF/VFE `media-ctl` pipeline configuration and `/dev/i2c-4` VCM permissions | GPL-2.0-or-later |
| `usr/local/sbin/ztos-fastcharge`, `etc/systemd/system/ztos-fastcharge.service`, `etc/udev/rules.d/96-ztos-fastcharge.rules` | `qcom-smbchg-usb` thermal-aware charging current limit helper (up to 2 A on DCP/CDP) | GPL-2.0-or-later |
| `etc/sysctl.d/99-ztos-perf.conf`, `usr/local/sbin/ztos-memory-policy`, `usr/local/bin/ztmetro-session`, `etc/systemd/system/ztos-gpu-tuning.service`, `etc/udev/rules.d/{60,99}-*-perf.rules` | VM reclaim, `1.5 GiB` zram policy, Adreno 506 min freq, eMMC read-ahead, and Wayland/Qt/WebKit tuning | |
| `etc/modules-load.d/leds.conf`, `etc/udev/rules.d/91-ztos-haptics.rules`, `92-ztos-leds.rules`, `vendor/ztos/*`, `etc/ztmetro/config` | `white:indicator` timer trigger, `spmi_haptics` permissions, ztOSIAL manifest (`scale = 1.67`), and presets | |

To rebuild the userspace helpers on aarch64 Arch Linux ARM:

```sh
make -C userspace install
```

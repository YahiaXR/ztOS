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
compilation (`aw87319` + `ztoscorenetworkingd-mm`), and troubleshooting guide, see
the `install.markdown` section in [`../../docs/devices/xiaomi-rosy/device.json`](../../docs/devices/xiaomi-rosy/device.json).

## What works

- **Display & GPU:** `720×1440` DSI panel (`1.67×` ztMETRO scale), backlight control,
  Adreno 506 OpenGL ES 3.1 via Mesa `freedreno` (`ztos-gpu-tuning.service` sets
  minimum GPU devfreq floor to 320 MHz, udev sets devfreq polling and eMMC read-ahead).
- **Touch & keys:** FocalTech `ft5x06` touchscreen, power and volume keys, SPMI
  haptics (`spmi_haptics`), white notification LED (`white:indicator`).
- **Power & charging:** `qcom-battery` fuel gauge, `qcom-smbchg-usb` fast charging
  up to 2.0 A on DCP/CDP (`ztos-fastcharge` + udev rule), `s2idle` suspend.
- **Connectivity:** WCN3620 Wi-Fi (power save disabled for reliability) and Bluetooth
  (`zrn-bluetooth.service` + WirePlumber A2DP/HFP AG profiles), USB networking.
- **Audio:** ALSA UCM2 routing (`Xiaomi/rosy/HiFi.conf`) for Earpiece, Speaker,
  Headphones (3.5 mm jack), and Microphones, plus userspace AW87319 external
  speaker amplifier driver (`userspace/aw87319.c` + `aw87319.service`).
- **Modem:** SIM provisioning over QMI/QRTR (`ztoscorenetworking-modem`), ModemManager
  integration, SMS, and voice calls with `hw:0,4` Q6Voice DSP audio routing
  (`ztmetro/modemd/ztoscorenetworkingd-mm.c`).
- **Cameras:** Rear Sony `IMX486` (`12 MP`) with `dw9714` VCM autofocus and front
  `OV5675` (`5 MP`) via `ztos-camera-setup` (`media-ctl` CAMSS pipeline) and
  `ztcamera` (`ztmetro/camera/camss-isp.h`).

Waydroid is disabled (`binder = "none"` in `device.toml` and `manifest.toml`) because
`linux-postmarketos-qcom-msm8953` does not enable `CONFIG_ANDROID_BINDERFS`.

## Where the overlay and driver files come from

| Files | Purpose | Licence |
|---|---|---|
| `userspace/aw87319.c`, `userspace/Makefile`, `etc/systemd/system/aw87319.service` | Userspace I2C (`7af8000.i2c`, `0x58`) + GPIO 96 control for the AW87319 speaker amplifier | GPL-2.0-or-later |
| `usr/share/alsa/ucm2/` (`conf.d/xiaomi-rosy`, `Xiaomi/rosy`, `codecs/msm8953-wcd`) | ALSA UCM2 mixer sequences for `msm8953-wcd` + AW87319 Speaker/Earpiece/Headphones/Mic routing | BSD-3-Clause |
| `etc/wireplumber/wireplumber.conf.d/*.conf` | S16LE 48 kHz QDSP6 buffering (`1024×4`), ALSA suspend guard, and WCN3620 Bluetooth codecs/profiles | |
| `usr/local/sbin/ztoscorenetworking-modem`, `etc/systemd/system/ztoscorenetworking*.service`, `etc/polkit-1/rules.d/50-ztos-modemmanager.rules` | QRTR/QMI SIM provisioning, ModemManager activation, and `ztoscorenetworkingd-mm` Q6Voice call routing | GPL-2.0-or-later |
| `usr/local/bin/ztos-camera-setup`, `etc/udev/rules.d/99-ztos-cam-vcm.rules` | CAMSS CSI/ISPIF/VFE `media-ctl` pipeline configuration and `/dev/i2c-4` VCM permissions | GPL-2.0-or-later |
| `usr/local/sbin/ztos-fastcharge`, `etc/systemd/system/ztos-fastcharge.service`, `etc/udev/rules.d/96-ztos-fastcharge.rules` | `qcom-smbchg-usb` thermal-aware charging current limit helper (up to 2 A on DCP/CDP) | GPL-2.0-or-later |
| `etc/systemd/system/ztos-gpu-tuning.service`, `etc/systemd/system/zrn-bluetooth.service`, `etc/modules-load.d/leds.conf`, `etc/udev/rules.d/*.rules` | Adreno 506 min frequency, eMMC tuning, Wi-Fi power_save off, Bluetooth rfkill unblock, haptics and LED permissions | |
| `vendor/ztos/manifest.toml`, `vendor/ztos/systemd/90-ztos-vendor.preset`, `etc/ztmetro/config` | ztOSIAL hardware manifest (`scale = 1.67`) and vendor systemd unit preset | |

To rebuild the AW87319 userspace binary on aarch64 Arch Linux ARM:

```sh
make -C userspace install
```

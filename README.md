# ztOS — Xiaomi Redmi 5 (`xiaomi-rosy`)

**`0.2.3-BETA-1.3`** — Xiaomi Redmi 5 (`xiaomi-rosy`) port of [Zerone-Laboratories/ztOS](https://github.com/Zerone-Laboratories/ztOS), running the **ztMETRO** shell (Windows Phone 8.1 look and motion) on Arch Linux ARM (`aarch64`) and Linux `7.1.3-msm8953`.

This fork tracks the Redmi 5 (`xiaomi-rosy`) device bring-up, kernel, drivers, and system configuration, matching the stock `ztOS` architecture upstream.

> **Beta notice:** Your warranty is now void. Back up your stock partitions (`persist`, `modem`, `fsg`, `fsc`, `modemst1`, `modemst2`) before flashing or modifying partitions. You assume all risk.

**Jump to:** [Port Structure](#port-structure) · [Device Specs](#device-specs) · [Status](#status) · [System Components](#system-components) · [Submitting to devices.ztos.online](#submitting-to-devicesztosonline) · [License](#license)

---

## Port Structure

| Path | What it is |
|---|---|
| [`devices/xiaomi-rosy/README.md`](devices/xiaomi-rosy/README.md) | Hardware bring-up overview, flashing steps, and overlay provenance |
| [`devices/xiaomi-rosy/device.toml`](devices/xiaomi-rosy/device.toml) | `ztos-devices` / `ztConflo` device manifest (`msm8953`, `lk2nd-msm8953`) |
| [`devices/xiaomi-rosy/layer.sh`](devices/xiaomi-rosy/layer.sh) | Device layer installer script (vendor manifest, overlay, AW87319, `ztoscorenetworkingd-mm`) |
| [`devices/xiaomi-rosy/packages.txt`](devices/xiaomi-rosy/packages.txt) | Required Arch Linux ARM packages |
| [`devices/xiaomi-rosy/kernel/`](devices/xiaomi-rosy/kernel/) | Rear Sony `IMX486` camera driver and `sdm450-xiaomi-rosy.dts` `pm8953_l2`/AW87319 patch |
| [`devices/xiaomi-rosy/userspace/`](devices/xiaomi-rosy/userspace/) | Clean C source and Makefile for `aw87319`, `ztos-torch`, and `ztos-charger` |
| [`docs/devices/xiaomi-rosy/device.json`](docs/devices/xiaomi-rosy/device.json) | Device entry prepared for `https://devices.ztos.online/` |

---

## Device Specs

| Component | Details |
|---|---|
| Device | Xiaomi Redmi 5 (`xiaomi-rosy`) |
| SoC | Qualcomm Snapdragon 450 (`msm8953`, 8× ARM Cortex-A53 `aarch64`) |
| GPU | Qualcomm Adreno 506 (Freedreno / Mesa OpenGL ES) |
| Memory | 3 GB LPDDR3 (`2.7 GiB` usable Linux RAM) |
| Storage | 16 / 32 GB eMMC + microSD |
| Display | `720×1440` IPS LCD DSI panel (`60 Hz`, `1.67×` UI scale) |
| Touchscreen | FocalTech `ft5x06` multi-touch |
| Cameras | Rear 12 MP Sony `IMX486` (`dw9714` VCM autofocus) + Front 5 MP `OV5675` (QCOM CAMSS) |
| Kernel | `7.1.3-msm8953` (`#3-postmarketos-qcom-msm8953 SMP PREEMPT`) |
| Bootloader | `lk2nd` |
| OS Base | Arch Linux ARM (`aarch64`), systemd, `ztOS 0.2.3-BETA-1.3` |

---

## Status

Xiaomi Redmi 5 (`xiaomi-rosy`, Snapdragon 450 `msm8953`), Linux `7.1.3-msm8953`.

**Works**: tested on hardware. **Partial**: works with limitations noted. **Not started**: not yet implemented.

### Hardware

| Category | Feature | Status | Notes |
|---|---|---|---|
| Boot | Booting from internal storage (eMMC) via `lk2nd` | Works | Boots mainline `7.1.3-msm8953` to `greetd` + `ztmetro` |
| Display | Panel, `720×1440` | Works | DRM/KMS DSI scanout |
| Display | Brightness | Works | Backlight sysfs control |
| Touch | Touchscreen | Works | `generic ft5x06 (d0)`, multi-touch |
| Input | Power & volume keys | Works | Screen off/on, volume control |
| GPU | Adreno 506 (Freedreno) | Works | OpenGL ES hardware acceleration |
| CPU | 8× Cortex-A53, frequency scaling | Works | All 8 cores online with cpufreq scaling |
| Audio | Speaker, earpiece, headphones, mic | Works | `xiaomi-rosy` ALSA UCM2, PipeWire QDSP6 tuning, and `aw87319` speaker amplifier |
| Modem | Calls, SMS, SIM | Works | `ModemManager` + QMI/QRTR + Q6Voice (`hw:0,4` `VoiceMMode1`) |
| Camera | Rear `IMX486` & Front `OV5675` | Works | QCOM CAMSS Bayer ISP (`ztcamera` + `ztos-camera-setup`) and VCM autofocus |
| Network | Wi-Fi | Works | WCN3620 (`power_save off`) |
| Network | Bluetooth | Works | WCN3620 (`zrn-bluetooth` + PipeWire A2DP / HFP AG) |
| Network | USB networking | Works | `ssh alarm@172.16.42.1` |
| Storage | Internal eMMC + microSD | Works | Rootfs on `userdata`, microSD card supported |
| Sensors & LED | Ambient light, accel, gyro, notification LED | Works | Generic `ztOSIAL` backends; `white:indicator` sysfs LED permissions |
| Waydroid | Android apps | Broken | Kernel lacks `CONFIG_ANDROID_BINDERFS` |
| Other | Mobile data, proximity, GPS | Untested | Modem data/proximity/GPS not yet verified |

### Software

| Category | Feature | Status | Notes |
|---|---|---|---|
| Shell | ztMETRO: Start, tiles, app list, search, lock screen | Works | OpenGL ES accelerated Wayland compositor on `wlroots` |
| Shell | App switcher, Action Centre, on-screen keyboard | Works | Floating overlay OSK |
| Shell | Notifications & haptics | Works | `ztnotifyd` + system haptic feedback |
| Apps | Settings, Phone, Messaging, People, Files, Gallery, Camera | Works | Stock ztOS system apps |
| System | `ztos-sounds`, `ztoscorenetworkingd`, `ztos-splash` | Works | Stock system daemons and boot splash |
| SDK | ztOS SDK | Works | Python and Qt app runtime |

---

## System Components

| Name | What it is |
|---|---|
| `ztmetro` | Wayland compositor and shell (Start, app list, Action Centre, keyboard, lock screen) |
| `ztoscsf` | Sensor hub and sensor daemon framework (`ztoscsf-sensord`) |
| `ztoscorenetworkingd-mm` | Qualcomm `ModemManager` + Q6Voice (`hw:0,4`) daemon (`ztmetro/modemd/ztoscorenetworkingd-mm.c`) |
| `ztcamera` | Lumia Camera app with Qualcomm CAMSS Bayer ISP & VCM focus (`ztmetro/camera/camss-isp.h`) |
| `aw87319` | Userspace I2C/GPIO controller for the AW87319 speaker amplifier (`devices/xiaomi-rosy/userspace/aw87319.c`) |
| `ztos-torch` / `ztos-charger` | PMI8950 SPMI rear torch controller and framebuffer offline charging UI (`devices/xiaomi-rosy/userspace/`) |
| `zrnperfd` / `zrnmetrocore` | MSM8953 touch/GPU boost (`zrnperfd.c`), frame-resampling touch & pixel-snapped scroll (`zrnmetrocore.c`), zram/sysctl tuning |
| `ztosial` | ztOS Interface Abstraction Layer (`devices/xiaomi-rosy/vendor/ztos/manifest.toml` + `generic.py` hardware probes) |

---

## Submitting to devices.ztos.online

1. Place a real photo of your Redmi 5 running stock ztOS at `docs/devices/xiaomi-rosy/photo.jpg` (JPEG/PNG/WebP under 3 MB).
2. Add `"xiaomi-rosy"` to `docs/devices/index.json` (or submit directly using the **Add your port** form on [devices.ztos.online](https://devices.ztos.online/) with the metadata in [`docs/devices/xiaomi-rosy/device.json`](docs/devices/xiaomi-rosy/device.json)).
3. Open a pull request to `Zerone-Laboratories/ztOS` from `port/xiaomi-rosy` (leaving unrelated feature branches separate).

---

## License

Based on [**Zerone-Laboratories/ztOS**](https://github.com/Zerone-Laboratories/ztOS).

* **ztOS Userspace & Applications** (`ztmetro/`, `os/`, `sdk/`, installer, and system daemons): Licensed under the [GNU General Public License v3.0 or later](LICENSE) (**GPL-3.0-or-later**).
* **Linux Kernel Drivers & Device Trees** (`power/`, `haptics/`, `third_party/`, kernel patches, and DTS files): Licensed under the [GNU General Public License v2.0 only](https://www.gnu.org/licenses/old-licenses/gpl-2.0.html) (**GPL-2.0-only**), conforming to upstream Linux kernel licensing terms.

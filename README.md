# ztOS — Xiaomi Redmi 5 (`xiaomi-rosy`)

**`0.2.3-BETA-1.3`** — Xiaomi Redmi 5 (`xiaomi-rosy`) port of [Zerone-Laboratories/ztOS](https://github.com/Zerone-Laboratories/ztOS), running the **ztMETRO** shell (Windows Phone 8.1 look and motion) on Arch Linux ARM (`aarch64`) and Linux `7.1.3-msm8953`.

This fork tracks the Redmi 5 (`xiaomi-rosy`) device bring-up, kernel, drivers, and system configuration, matching the stock `ztOS` architecture upstream.

> **Beta notice:** Your warranty is now void. Back up your stock partitions (`persist`, `modem`, `fsg`, `fsc`, `modemst1`, `modemst2`) before flashing or modifying partitions. You assume all risk.

**Jump to:** [Device Specs](#device-specs) · [Status](#status) · [System Components](#system-components) · [Roadmap](#roadmap) · [License](#license)

---

## Device Specs

| Component | Details |
|---|---|
| Device | Xiaomi Redmi 5 (`xiaomi-rosy`) |
| SoC | Qualcomm Snapdragon 450 (`msm8953`, 8× ARM Cortex-A53 `aarch64`) |
| GPU | Qualcomm Adreno 506 (Freedreno / Mesa OpenGL ES) |
| Memory | 3 GB LPDDR3 (`2.7 GiB` usable Linux RAM) |
| Storage | 32 GB eMMC (`24.2 GiB` ext4 root on `/dev/mmcblk0p49`) + microSD (`/mnt/sdcard`) |
| Display | `720×1440` DSI panel (`60 Hz`) |
| Touchscreen | `generic ft5x06 (d0)` multi-touch |
| Rear Camera | Sony `IMX486` (QCOM CAMSS + VCM autofocus) |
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
| Audio | Speaker, earpiece, PipeWire | Works | `xiaomi-rosy` ALSA/PipeWire + `aw87319` amplifier |
| Modem | Calls & audio routing | Works | `ModemManager` + Q6Voice (`hw:0,4` `VoiceMMode1`) |
| Modem | SMS & cellular registration | Works | `ztoscorenetworkingd` (`libmm-glib`) |
| Camera | Rear (`IMX486`) | Partial | QCOM CAMSS + VCM focus working; front camera untested |
| Network | Wi-Fi | Works | NetworkManager Wi-Fi join/scan |
| Network | Bluetooth | Works | Scanning and pairing |
| Network | USB networking | Works | `ssh alarm@172.16.42.1` |
| Storage | Internal eMMC + microSD | Works | Rootfs on `/dev/mmcblk0p49`, microSD mounted on `/mnt/sdcard` |
| Sensors & Flash | Torch, proximity, ambient light | Works | Torch toggle, call proximity blanking, brightness |
| Other | Fingerprint, GPS | Not started | Hardware present; not yet integrated |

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
| `ztoscorenetworkingd` | Modem, voice calls (`Q6Voice`), SMS, and mobile data management (`ModemManager`) |
| `ztos-sounds` | System sound and media volume mixer over PipeWire |
| `ztosial` | ztOS Interface Abstraction Layer hardware backend |

---

## Roadmap

1. Upload the complete `devices/xiaomi-rosy/` device layer (overlays, ALSA/WirePlumber profiles, systemd/udev rules).
2. Upload the `7.1.3-msm8953` kernel configuration, DTS, firmware packaging, and `lk2nd` boot image build scripts.
3. Add step-by-step Redmi 5 (`rosy`) flashing and installation instructions.

---

## License

Based on [**Zerone-Laboratories/ztOS**](https://github.com/Zerone-Laboratories/ztOS).

* **ztOS Userspace & Applications** (`ztmetro/`, `os/`, `sdk/`, installer, and system daemons): Licensed under the [GNU General Public License v3.0 or later](LICENSE) (**GPL-3.0-or-later**).
* **Linux Kernel Drivers & Device Trees** (`power/`, `haptics/`, `third_party/`, kernel patches, and DTS files): Licensed under the [GNU General Public License v2.0 only](https://www.gnu.org/licenses/old-licenses/gpl-2.0.html) (**GPL-2.0-only**), conforming to upstream Linux kernel licensing terms.

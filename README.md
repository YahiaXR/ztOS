# ztOS — Xiaomi Redmi 5 (`xiaomi-rosy`)

**`0.2.3-BETA-1.3`** — Xiaomi Redmi 5 (`xiaomi-rosy`) fork of [Zerone-Laboratories/ztOS](https://github.com/Zerone-Laboratories/ztOS), running the **ztMETRO** Windows Phone 8.1 shell on Arch Linux ARM (`aarch64`) and Linux `7.1.3-msm8953`.

This fork tracks the Redmi 5 (`xiaomi-rosy`) bring-up, shell/keyboard refinements, native Metro apps, and hardware fixes prior to uploading the complete device tree, kernel/firmware package, and userspace source tree.

> **Beta notice:** This is an active hardware port. Back up your stock partitions (`persist`, `modem`, `fsg`, `fsc`, `modemst1`, `modemst2`) before flashing or modifying partitions. Your warranty is void and you assume all risk.

**Jump to:** [Device Specs](#device-specs) · [Hardware Status](#hardware-status) · [What's Included in This Port](#whats-included-in-this-port) · [Apps](#apps) · [Roadmap](#roadmap) · [Upstream & License](#upstream--license)

---

## Device Specs

| Component | Details |
|---|---|
| Device | Xiaomi Redmi 5 (`xiaomi-rosy`) |
| SoC | Qualcomm Snapdragon 450 (`msm8953`, 8× ARM Cortex-A53 `aarch64`) |
| GPU | Qualcomm Adreno 506 (Freedreno / Mesa OpenGL ES) |
| Memory | 3 GB LPDDR3 (`2.7 GiB` usable Linux RAM) |
| Storage | 32 GB eMMC (`24.2 GiB` ext4 root on `/dev/mmcblk0p49`) + `ext4` microSD mounted at `/mnt/sdcard` |
| Display | `720×1440` DSI panel (`60 Hz`, 2.0× logical scale / `360×720` WP points) |
| Touchscreen | `generic ft5x06 (d0)` multi-touch |
| Rear Camera | Sony `IMX486` (QCOM CAMSS + VCM autofocus) |
| Kernel | `7.1.3-msm8953` (`#3-postmarketos-qcom-msm8953 SMP PREEMPT`) |
| Bootloader | `lk2nd` |
| OS Base | Arch Linux ARM (`aarch64`), systemd, `ztOS 0.2.3-BETA-1.3` |

---

## Hardware Status

In postmarketOS style: **Works** (tested on hardware), **Partial** (works with limitations noted), **Not started** (not yet implemented).

### Hardware

| Category | Feature | Status | Notes |
|---|---|---|---|
| Boot | Internal eMMC + `lk2nd` | Works | Boots mainline `7.1.3-msm8953` cleanly to `greetd` + `ztmetro` |
| Display | Panel (`720×1440`, `60 Hz`) | Works | DRM/KMS scanout with software colour temperature / brightness |
| Touch | `ft5x06` multi-touch | Works | Multi-touch gestures, edge swipes, drag physics, OSK responsiveness |
| Input | Power & Volume keys | Works | Short-press sleep/wake, 1.2s power hold slide-to-power-off, volume steps |
| GPU | Adreno 506 (Freedreno) | Works | OpenGL ES accelerated compositor (`ztmetro`), hardware-accelerated apps & video playback |
| CPU | 8× Cortex-A53 SMP | Works | Frequency scaling tuned for responsive UI scrolling and low-latency input |
| Audio | Speaker, PipeWire, Earpiece | Works | `xiaomi-rosy` ALSA/PipeWire + `aw87319` amp, WP 8.1 charging sound, independent Ringer/Notifications vs Media/Apps volume |
| Modem | Calls & Ringing | Works | `ModemManager` + Q6Voice (`hw:0,4` `VoiceMMode1`), incoming call ringing, post-call unlock handling |
| Modem | SMS & Signal status | Works | SMS send/receive via `ztoscorenetworkingd`; clean signal indicator when offline or without active carrier |
| Camera | Rear (`IMX486`) | Partial | Custom QCOM CAMSS ISP, 4-thread fixed-point viewfinder, orientation correction, VCM tap-to-focus & shutter lock in `ztCamera` |
| Network | Wi-Fi & Bluetooth | Works | NetworkManager Wi-Fi + Bluetooth pairing/scanning |
| Network | USB Networking | Works | SSH over USB gadget (`ssh alarm@172.16.42.1`) |
| Storage | eMMC + microSD (`ext4`) | Works | Media/Pictures directories routed to `/mnt/sdcard` |
| Sensors & Flash | Torch, Proximity, Light | Works | Torch quick action, call proximity blanking, brightness control |
| Other | Fingerprint, GPS, Front Camera | Not started | Hardware present; not wired into lock/shell yet |

---

## What's Included in This Port

- **WP 8.1 Shell & System Enhancements (`ztmetro` & `ztos-splash`):**
  - Windows Phone 8.1 slide-down-to-power-off overlay with lock-screen wallpaper curtain, damped idle bounce, `"slide down to power off"`, and `"goodbye"` shutdown splash (upstreamed in [Zerone-Laboratories/ztOS#31](https://github.com/Zerone-Laboratories/ztOS/pull/31)).
  - Authentic WP 8.1 Start screen, Home button, non-cube/non-hinge live tile animations, and Windows Phone 8.1 charging chimes.
  - Independent **Ringer + Notifications** volume vs **Media + Apps** per-stream volume scaling via `ztos-sounds` / PipeWire.
- **Gboard-Grade Offline Keyboard Engine (`1:1` WP 8.1 UI):**
  - `50,796`-word English conversational frequency dictionary with contraction expansion (`don't`, `I'm`, `can't`, etc.) and common fast-fixes.
  - QWERTY spatial Damerau-Levenshtein typo correction, context bigram boosting during typing, O(1) hit-target expansion, and persistent personal frequency/bigram learning.
  - Full `1,910`-emoji keyword lookup (`4,075` keywords from GTK4 CLDR + texting aliases) with inflection stemming and sticky multi-tap emoji insertion on the suggestion bar.
  - Universal Unicode/emoji commit support (both `text-input-v3` and dynamic XKB keymap fallback for `ZrnMetroCore` apps), double-tap Shift Caps Lock, Backspace-undo-autocorrect, smart punctuation pull-back, and double-space to period.

---

## Apps

Native Wayland/OpenGL apps and system utilities installed alongside `ztmetro`:

| Binary | App / Role |
|---|---|
| `ztmetro` | Windows Phone 8.1 Wayland compositor, Start, App List, Lock screen, Action Centre, OSK |
| `ztwebbrowser` | **Encore** — WP 8.1 IE-inspired GPU-accelerated browser with adblock & improved touch scrolling |
| `ztdiscord` | Native Discord client with blinking composer cursor, live tiles, GIF/emoji/sticker pickers, FakeNitro, notifications |
| `ztspotify` | Zune / WP 8.1-styled Spotify client with Up Next, Liked Songs pivot, and live tiles |
| `ztreddit` | Baconit-inspired native Reddit client with live tiles |
| `ztmusic` | Zune / MixRadio-style local music player |
| `ztcamera` | Rear `IMX486` camera app with custom ISP pipeline and VCM autofocus |
| `ztphone`, `ztmessages`, `ztcontacts` | Native dialer (Q6Voice), SMS messaging, and contacts |
| `ztsettings`, `ztdevices`, `ztpower`, `ztsound` | System settings, hardware inspection, power, and volume/sound controls |
| `ztfiles`, `ztgallery`, `ztnotes`, `ztweather`, `ztcalc`, `ztclock`, `ztcalendar`, `ztstore`, `ztapps` | Built-in Metro utilities and app launcher/store |

---

## Roadmap

Upcoming uploads to complete the full open-source Redmi 5 release on this fork:

1. Full `devices/xiaomi-rosy/` device layer (config, overlays, udev/systemd rules, ALSA/WirePlumber profiles).
2. Linux `7.1.3-msm8953` kernel config, DTS, firmware packaging, and `lk2nd` boot image build scripts.
3. Full `ztmetro/` shell, `osk-suggest.h`, `ztos-sounds`, `ztoscorenetworkingd`, `ztcamera`, and native app source trees.
4. Step-by-step Redmi 5 (`rosy`) flashing and installation instructions.

---

## Upstream & License

Based on [**Zerone-Laboratories/ztOS**](https://github.com/Zerone-Laboratories/ztOS). See [WHAT IS WHERE](https://github.com/Zerone-Laboratories/ztOS#what-is-where) and [sdk/README.md](sdk/README.md) for upstream repository structure and SDK documentation.

* **ztOS Userspace & Applications** (`ztmetro/`, `os/`, `sdk/`, installer, and system daemons): Licensed under the [GNU General Public License v3.0 or later](LICENSE) (**GPL-3.0-or-later**).
* **Linux Kernel Drivers & Device Trees** (`power/`, `haptics/`, `third_party/`, kernel patches, and DTS files): Licensed under the [GNU General Public License v2.0 only](https://www.gnu.org/licenses/old-licenses/gpl-2.0.html) (**GPL-2.0-only**), conforming to upstream Linux kernel licensing terms.

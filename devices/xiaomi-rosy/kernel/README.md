# Xiaomi Redmi 5 (`xiaomi-rosy`) Kernel Additions (`7.1.3-msm8953`)

Stock `linux-postmarketos-qcom-msm8953` (`7.1.3`) boots `xiaomi-rosy` out of the
box with display, touch, Wi-Fi, Bluetooth, modem, audio DSP, SPMI haptics, and
the front `OV5675` camera. However, upstream `7.1.3` does not include the Sony
`IMX486` rear 12 MP camera sensor driver or the `sdm450-xiaomi-rosy.dts` sensor
power/clock/I2C wiring (`pm8953_l2` `1.20–1.225 V`, `csiphy0`, `cci_i2c0`,
`awinic,aw87319@58`).

## Files

- `imx486.c` — Sony IMX486 12 MP MIPI CSI-2 image sensor driver (`GPL-2.0`).
- `0001-xiaomi-rosy-rear-imx486-and-aw87319.patch` — Adds `csiphy0` /
  `imx486@1a` (using `pm8953_l2` DVDD and `tlmm gpio40` reset), `pm8953_l2`
  bounds, `i2c_8` AW87319 node, and `CONFIG_VIDEO_IMX486` Kconfig/Makefile entries.

## Applying to `linux-postmarketos-qcom-msm8953` (`7.1.3`)

```sh
cp imx486.c /path/to/linux-7.1.3/drivers/media/i2c/imx486.c
patch -d /path/to/linux-7.1.3 -p1 < 0001-xiaomi-rosy-rear-imx486-and-aw87319.patch
# Enable CONFIG_VIDEO_IMX486=m in your kernel config, then build Image.gz, modules, and:
# arch/arm64/boot/dts/qcom/sdm450-xiaomi-rosy.dtb
```

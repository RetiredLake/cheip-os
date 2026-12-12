# Galaxy Tab A 9.7 with S Pen (SM-P550): related work

What others have already done that this port can reuse. That means Cheip OS
forks and pull requests for Samsung tablets from the same years, plus the
work outside Cheip OS (lk2nd, mainline Linux, postmarketOS) that already
covers this tablet.

A snapshot from 11 December 2026, taken from the 101 forks of
[cheipstudio-cmyk/cheip-os](https://github.com/cheipstudio-cmyk/cheip-os),
its pull requests and its issues. Forks change every day, so open the link
before relying on a detail.

## In short

- **lk2nd already knows this tablet.** Since 29 November 2026 its
  `apq8016-samsung.dts` has a `gt5note10wifi` entry. lk2nd recognises the
  P550 by its bootloader version (`P550*`) and starts it with the mainline
  device tree of the SM-T550 (`msm8916-samsung-gt510`). It is not in an
  lk2nd release yet, so build lk2nd from `main`.
- **The P550 is an SM-T550 with a pen.** Samsung's own device tree for the
  P550 differs from the T550's in one node only, the Wacom digitizer. The
  panel is the same (S6D7AA0 / LTL101AT01, 768x1024), and so are the Atmel
  mXT1664T touchscreen, the sensors, the battery, Wi-Fi and sound. What the
  mainline T550 device tree does should work here unchanged.
- **postmarketOS needs no package for this tablet.** The T550 package was
  archived in 2026. The generic `device-qcom-msm8916` (testing) boots any
  MSM8916 device through lk2nd, and lk2nd picks the device tree. For Cheip
  OS that means `pmos_device` `qcom-msm8916` and `arch` `aarch64`.
- **The real driver work is the S Pen.** Mainline has a driver for
  Samsung's Wacom W9000-series digitizers (`wacom_w9000`): that is the lead.
- **Nobody else in Cheip OS works on this tablet or its chip.** The other
  Samsung tablets in forks use an Exynos 4212, an Exynos 7870, a Spreadtrum
  SC9830i and a Snapdragon 662. Two things carry over from them:
  - the Samsung side: Download mode, TWRP, BOOT partition size, EFS;
  - the tablet side of the shell: rotation, hardware keys, no modem.

  The closest technical model is in main already: the Lenovo Yoga Tab 3,
  lk2nd plus the msm8916 kernel package.

## Samsung tablets in Cheip OS forks and pull requests

| Device | Chip | Where | State |
|---|---|---|---|
| Galaxy Tab A 7.0 (2016) LTE, SM-T285M (`samsung-gtexslte`) | Spreadtrum SC9830i, armv7 | [maiconjs, `gtexslte-port`](https://github.com/maiconjs/cheip-os/tree/gtexslte-port) | No pull request. Up to date with main. |
| Galaxy Tab 3 8.0 WiFi, SM-T310 (`samsung-lt01`) | Exynos 4212, armv7 | [mrc04d, `port-samsung-lt01`](https://github.com/mrc04d/cheip-os/tree/port-samsung-lt01) | No pull request. Last commit 9 December, 245 commits behind main. |
| Galaxy Tab A 10.1 (2016) LTE, SM-T585 (`samsung-gtaxllte`) | Exynos 7870, aarch64 | [Eyad-Ayman, `samsung-gtaxllte`](https://github.com/Eyad-Ayman/cheip-os/tree/samsung-gtaxllte), [#74](https://github.com/cheipstudio-cmyk/cheip-os/pull/74) | Pull request open. |
| Galaxy Tab A7 10.4 (2020), SM-T500 (`samsung-gta4l`) | Snapdragon 662, aarch64 | [Kerem4838, `port/gta4l-uboot`](https://github.com/Kerem4838/cheip-os/tree/port/gta4l-uboot), [#125](https://github.com/cheipstudio-cmyk/cheip-os/pull/125) | Pull request open, waiting for a clean boot log. |

### Galaxy Tab A 7.0 (2016) LTE

- Boots Cheip OS 0.6.34 on mainline Linux 6.18 with its own device tree.
  - The rootfs is on a microSD card and boots from the Samsung RECOVERY
    partition.
  - Android stays untouched on the eMMC, which the kernel keeps read-only.
- Works: display, Wi-Fi, Bluetooth, audio, charging, GPU (Lima), USB,
  vibration.
- Missing: touch, rotation, modem, camera, suspend.
- Issue [#1](https://github.com/cheipstudio-cmyk/cheip-os/issues/1) asks
  for this tablet and is labelled `port: not supported`, because the SC9830
  has no mainline kernel. This fork shows that it can boot one.
- **Worth taking:** the shell's tablet changes. None of them are upstream:
  - display and touch kept in step when the panel is mounted rotated (the
    linuxkms input path);
  - rotation to all four sides, with a fallback when there is no mount
    matrix;
  - DRM blanking while the screen is off;
  - tablet Home, Back and Menu keys.

  The branch mixes shell changes and device files. Anything taken from it
  goes upstream as its own shared-system pull request.

### Galaxy Tab 3 8.0 WiFi

- Plain postmarketOS boots with SSH over USB. The Cheip OS packaging was in
  progress.
- Works: display, touch, USB, Wi-Fi, Bluetooth, audio, battery, charging,
  GPU, sensors, backlight.
- Installs from TWRP without lk2nd:
  - `boot.img` goes to the 8 MiB BOOT partition and the raw image to
    USERDATA;
  - the GPT backup header is then moved to the end of USERDATA so the kernel
    finds the inner partitions;
  - EFS is saved first.
- **Worth taking:**
  - `install.json` and the README as a model for a Samsung TWRP install;
  - the shell change that hides Phone and Messages when there is no modem.
    That matters on a Wi-Fi-only tablet, and upstream does not do it yet.
- Problems it worked around that may hit this port too:
  - pmbootstrap image assembly on edge lost `/usr/bin` and other top-level
    folders (`rebuild-image.sh`);
  - the first-boot root resize did not run;
  - rebinding the USB gadget at boot broke bulk transfers on its dwc2
    controller.
- Its unofficial image workflow signs packages with a throwaway key, so
  those builds get no updates over the air.

### Galaxy Tab A 10.1 (2016) LTE

- A mainline device tree on the close-to-mainline Exynos 7870 kernel.
  - The display works on Linux 7.1 after a DSIM header FIFO fix.
  - Touch works (`stmfts` extended for FTS version 5).
- Flashed with Heimdall (`heimdall-bootimg`, Exynos DT image) from Download
  mode.
- **Worth taking:**
  - `build.sh` runs pmbootstrap in GitHub Actions and refuses a `boot.img`
    bigger than the BOOT partition;
  - an lzma initramfs and OpenRC to save space;
  - ramoops at the address TWRP reads, so the log of a failed boot can be
    read afterwards.
- Review on [#74](https://github.com/cheipstudio-cmyk/cheip-os/pull/74):
  the owner asks to drop the `.github/workflows` file and update the
  branch, and then it goes in. Workflows stay in the fork; the pull request
  carries `devices/<codename>/` only.

### Galaxy Tab A7 10.4 (2020)

- Newer than this tablet, but also a Samsung tablet on mainline.
- Mainline 7.2 through a U-Boot chainloaded from Samsung's bootloader, with
  no lk2nd. The base port is
  [limonabisi/pmaports-gta4l](https://github.com/limonabisi/pmaports-gta4l).
- The pull request reports reaching the Cheip OS lock screen.
- Review on [#125](https://github.com/cheipstudio-cmyk/cheip-os/pull/125):
  firmware fixes done by hand belong in the device package, so a fresh image
  works without manual steps.

### Samsung tablets people asked for, with no port yet

These come from the issues:

- Galaxy Tab 4 SM-T231 (Marvell PXA1088,
  [#84](https://github.com/cheipstudio-cmyk/cheip-os/issues/84));
- Galaxy Tab 2 10.1 P5100 (TI OMAP4430,
  [#80](https://github.com/cheipstudio-cmyk/cheip-os/issues/80));
- Galaxy Tab A 8.0 2019 SM-T290
  ([#30](https://github.com/cheipstudio-cmyk/cheip-os/issues/30)) and
  SM-T295 ([#47](https://github.com/cheipstudio-cmyk/cheip-os/issues/47));
- Galaxy Tab A 8.4 2020
  ([#52](https://github.com/cheipstudio-cmyk/cheip-os/issues/52)).

Nobody has asked for the SM-T550 or the SM-P550. Opening a device request
and saying it is being ported gets it `port: in progress`
([OFFICIAL-PORTS.md](../../docs/OFFICIAL-PORTS.md), steps 1 and 2).

## Close relatives that are not Samsung tablets

- **Lenovo Yoga Tab 3** ([`lenovo-lxf-p5100`](../lenovo-lxf-p5100), in
  main, [#22](https://github.com/cheipstudio-cmyk/cheip-os/pull/22)): an
  MSM8909 tablet.
  - `build.sh` builds lk2nd from upstream with
    [`lk/cheip-sd.patch`](../../lk/cheip-sd.patch).
  - The kernel patches apply on top of `linux-postmarketos-qcom-msm8916`.
  - It runs from a microSD card after a `fastboot boot` of lk2nd, so nothing
    is written to the tablet.
  - This port's `build.sh` and `kernel/` can follow it almost line for line,
    with the `lk2nd-msm8916` target.
- **Galaxy S4** ([`samsung-jflte`](../samsung-jflte), in main,
  [#39](https://github.com/cheipstudio-cmyk/cheip-os/pull/39)):
  - Samsung with lk2nd and an install from TWRP;
  - the shell on plain KMS (`SLINT_BACKEND=linuxkms-skia-opengl`);
  - hardware Home, Back and Menu keys and touch keys, merged
    ([#40](https://github.com/cheipstudio-cmyk/cheip-os/pull/40),
    [#71](https://github.com/cheipstudio-cmyk/cheip-os/pull/71));
  - open pull requests for the charging current
    ([#175](https://github.com/cheipstudio-cmyk/cheip-os/pull/175)) and for
    cameras with their own ISP
    ([#169](https://github.com/cheipstudio-cmyk/cheip-os/pull/169),
    [#170](https://github.com/cheipstudio-cmyk/cheip-os/pull/170)).
- **Mi Pad 4** ([BuiltByLou, `xiaomi-clover`](https://github.com/BuiltByLou/cheip-os/tree/xiaomi-clover),
  [#99](https://github.com/cheipstudio-cmyk/cheip-os/pull/99), closed by its
  author). Tablet tips:
  - `SLINT_SCALE_FACTOR=2` on a dense 8-inch panel;
  - check the exact board variant before choosing a device tree.

## Other Samsung and lk2nd work in forks

- **Samsung phones**, nothing for this tablet:
  - Galaxy A70 ([#93](https://github.com/cheipstudio-cmyk/cheip-os/pull/93),
    not booted);
  - Galaxy A12 SM-A125F, MediaTek
    ([Kiran7321's main](https://github.com/Kiran7321/cheip-os));
  - a Galaxy A50 boot image workflow
    ([ngnhatdang2314-2890's main](https://github.com/ngnhatdang2314-2890/cheip-os)).
- **lk2nd built in GitHub Actions**, patterns for a workflow in a fork:
  - [Jmr13](https://github.com/Jmr13/cheip-os): vivo Y55A, MSM8937, with
    `lk/aboot-fastboot-fix.patch` and the image published to an
    `lk2nd-build` branch;
  - [yepzoe](https://github.com/yepzoe/cheip-os): Redmi Note 4 `mido`,
    lk1st and lk2nd;
  - [mGuermoud](https://github.com/mGuermoud/cheip-os): Lumia 920 lk1st.
- **Rotation:** [ozero, `kionix-accel-matrix`](https://github.com/ozero/cheip-os/tree/kionix-accel-matrix)
  makes the shell also read `in_accel_mount_matrix`. Upstream reads
  `in_mount_matrix` only. The LIS2HH12 in this tablet is an st_sensors
  device, which should expose `in_mount_matrix`; check on the tablet.

## Outside Cheip OS: what exists for the SM-P550

### lk2nd

- [`apq8016-samsung.dts`](https://github.com/msm8916-mainline/lk2nd/blob/main/lk2nd/device/dts/msm8916/apq8016-samsung.dts),
  node `gt5note10wifi`:
  - compatible `samsung,gt5note10wifi`, `samsung,gt510wifi`,
    `samsung,gt510`;
  - matched by bootloader `P550*`;
  - device tree `msm8916-samsung-gt510`;
  - Home key on GPIO 109.
- Added by [lk2nd#783](https://github.com/msm8916-mainline/lk2nd/pull/783)
  (commit [`09fb57e`](https://github.com/msm8916-mainline/lk2nd/commit/09fb57ef0)),
  opened 14 November and merged 29 November 2026.
  - A new device entry, 22 lines, so that postmarketOS's generic
    `qcom-msm8916` image can boot.
  - It only maps the P550 to the T550's device tree. There is no S Pen or
    kernel work in it, despite the title.
  - Its author booted the generic image with it, but did not list what else
    works. They left out the LTE sibling (SM-P555, `gt5note10lte`) because
    they cannot test it.
  - No other P550 work by them was found, in msm8916-mainline or in
    pmaports.
- Not in a release yet (the latest is 23.1, from July 2026), so build from
  `main`.
- The build target is `lk2nd-msm8916` (it covers the APQ8016), with
  `lk/cheip-sd.patch`.
- Samsung has no fastboot. The first lk2nd goes to the BOOT partition from
  Download mode with Heimdall or Odin, or from TWRP. After that, lk2nd's own
  fastboot does the rest, including `fastboot boot`, which tests a kernel
  from RAM without writing anything.

### Mainline Linux

- [`msm8916-samsung-gt5-common.dtsi`](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/arch/arm64/boot/dts/qcom/msm8916-samsung-gt5-common.dtsi)
  and
  [`msm8916-samsung-gt510.dts`](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/arch/arm64/boot/dts/qcom/msm8916-samsung-gt510.dts),
  also in msm8916-mainline's `wip/msm8916/7.0` branch. They enable:
  - the S6D7AA0 panel on DSI and the Atmel mXT touchscreen (I2C 5, `0x4a`);
  - the Adreno 306 GPU, Venus video and a PWM vibrator;
  - the MAX98357A speaker amp;
  - WCN3660B Wi-Fi and Bluetooth;
  - the LIS2HH12 accelerometer, the CM3323 light sensor and the cover hall
    sensor;
  - the MAX77849 fuel gauge;
  - the volume and Home keys.
- The [postmarketOS wiki page for the T550](https://wiki.nura.eco/wiki/Samsung_Galaxy_Tab_A_9.7_2015_(samsung-gt510))
  lists display, touch, GPU, audio (headset, mic, speaker through the amp)
  and Bluetooth as working. The fuel gauge works with the mainline driver;
  the charger "may work unconfigured".

### postmarketOS (Nura)

- pmaports now lives at
  [gitlab.nura.eco/nura/pmaports](https://gitlab.nura.eco/nura/pmaports).
- `device-samsung-gt510` and `device-samsung-gt58` moved to
  `device/archived/`.
- [`device-qcom-msm8916`](https://gitlab.nura.eco/nura/pmaports/-/tree/main/device/testing/device-qcom-msm8916)
  (testing) is one image for every MSM8916 device:
  - aarch64, booted through extlinux;
  - it ships every `qcom/msm8*16-*` and `qcom/apq8016-*` device tree, and
    lk2nd picks the right one;
  - the kernel is `linux-postmarketos-qcom-msm8916`.

### Samsung's kernel source

- [msm8916-mainline/linux-downstream](https://github.com/msm8916-mainline/linux-downstream/tree/SM-T550),
  branch `SM-T550`, has
  [`msm8916-sec-gt5note10wifi-eur-r07.dts`](https://github.com/msm8916-mainline/linux-downstream/blob/SM-T550/arch/arm/boot/dts/samsung/msm8916/msm8916-sec-gt5note10wifi-eur-r07.dts),
  which includes `msm8916-sec-gt5note10lte-eur-r07.dtsi`. This replaces the
  download from Samsung's open source site for the device tree.
- Compared with `gt510lte-eur-r07.dtsi`, the only extra node is the Wacom
  digitizer (`wacom_g5sp_i2c@56`):
  - bus: BLSP1 QUP3 I2C (`0x78b7000`, `blsp_i2c3` in mainline);
  - address `0x56`;
  - GPIOs: IRQ on 49, power enable on 17, pen detect on 101, firmware mode
    on 106, sense on 31;
  - coordinates 14745 x 19660, pressure 0 to 2047.

### The S Pen

- Mainline driver:
  [`drivers/input/touchscreen/wacom_w9000.c`](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/input/touchscreen/wacom_w9000.c),
  binding `wacom,w9007a-lt03.yaml`:
  - compatibles `wacom,w9002`, `wacom,w9007a-lt03` (Galaxy Note 10.1 2014)
    and `wacom,w9007a-v1`;
  - properties `vdd-supply`, `flash-mode-gpios`, `reset-gpios`.
- Downstream calls the P550's controller "G5SP" (firmware MPU `0x2A`).
  Whether it speaks the same protocol is the first thing to test.
- The device tree change would be:
  - a new `msm8916-samsung-gt5note10wifi.dts` on top of `gt510.dts`;
  - a one-line lk2nd change (`lk2nd,dtb-files`) so lk2nd starts it.

  Until upstream takes them, both can be carried as patches in this folder.

### Android trees

LineageOS device trees for the P550 exist, for example
[retiredtab/twrp_device_samsung_gt5note10wifi](https://github.com/retiredtab/twrp_device_samsung_gt5note10wifi),
[BobbyDev21/android_device_samsung_gt5note10wifi](https://github.com/BobbyDev21/android_device_samsung_gt5note10wifi)
and
[aala27/android_device_samsung_gt5note10wifi](https://github.com/aala27/android_device_samsung_gt5note10wifi).
They are useful for firmware file names and for how stock Android drives
the pen, but the mainline port does not need them.

## What this changes in the plan

1. Open a device request for the SM-P550 and say it is being ported.
2. `build.sh` modelled on the Lenovo one: `lk2nd-msm8916` with
   `lk/cheip-sd.patch`, built in GitHub Actions in the fork.
3. lk2nd to BOOT and plain postmarketOS (the generic `qcom-msm8916` image,
   kernel variant `extlinux`) to userdata, both from TWRP with `adb push`
   to the partitions' block devices.
   - Before writing, check in TWRP which `mmcblk0p` each name points to
     (`/dev/block/platform/*/by-name/`).
   - lk2nd finds the image there by itself: it reads the partition table
     inside userdata and starts `extlinux/extlinux.conf` from its boot
     partition.
   - Android is not kept next to lk2nd: its data partition is replaced.
     The way back is the backup's `boot` and `userdata` images, written
     the same way.
4. Check display, touch, Wi-Fi and sound with the T550 device tree, over
   ssh on USB (`user@172.16.42.1`).
5. Cheip OS on top:
   - the aarch64 build (the Cortex-A53 baseline is in main already,
     [#123](https://github.com/cheipstudio-cmyk/cheip-os/pull/123));
   - the shell on plain KMS, never the `*-mdp` backends (they write
     MSM8226 registers).
   - Done on 12 December 2026 with the 0.6.42 release's aarch64 shell,
     put on the running postmarketOS over ssh (`deploy.sh`, see the
     README): `cheip-session` picks `linuxkms-femtovg` on the GPU by
     itself.
6. S Pen: the device tree and lk2nd patches above, trying `wacom_w9000`.
7. Shared-system follow-ups, in separate pull requests: hide Phone and
   Messages when there is no modem (the Tab 3 8.0 fork has a version), and
   the tablet rotation fixes from the Tab A 7.0 fork, if this tablet needs
   them.

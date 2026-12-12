# Galaxy Tab A 9.7 with S Pen (SM-P550)

Codename `gt5note10wifi`, APQ8016 (MSM8916), 2 GB RAM, Adreno 306,
768x1024. Status: port. What others already did for this tablet:
[RELATED-WORK.md](RELATED-WORK.md).

## How it starts

1. **lk2nd in BOOT.** Built by `build.sh` (lk2nd `main` plus
   `lk/cheip-sd.patch`). It recognises the tablet by its bootloader
   version (`P550*`) and picks the mainline device tree of the SM-T550
   (`msm8916-samsung-gt510`): the P550 differs from the T550 only in the
   Wacom digitizer.
2. **postmarketOS in userdata.** The generic `qcom-msm8916` image, kernel
   variant `extlinux`, systemd. lk2nd finds the partition table inside
   userdata and starts `extlinux/extlinux.conf` from its boot partition.
3. **Cheip OS on top**, put there over ssh by `deploy.sh`: the shell from
   a release's aarch64 `cheip-shell` package and the systemd service in
   `files/`. The shell draws with FemtoVG on the GPU at scale 1, which
   gives the tablet layout (`files/shell.env`).

Stock partitions stay as they are: nothing here writes the bootloader,
`efs`, `modemst1`/`modemst2`/`fsg` or `persist`.

## Install

You need TWRP on the tablet, adb on the computer, and a backup of `boot`
and `userdata` (the way back is to write those two images again).

1. **lk2nd and postmarketOS, from TWRP.** Build both with
   `.github/workflows/p550-bringup.yml` in a fork (jobs `lk2nd` and
   `pmos-console`), unpack the image (`xz -d`), start TWRP, then:

   ```sh
   adb shell ls -l /dev/block/bootdevice/by-name/ | grep -E " (boot|userdata) "
   adb push lk2nd-msm8916.img /dev/block/mmcblk0p16     # boot: check the number
   adb shell umount /data
   adb push qcom-msm8916.img /dev/block/mmcblk0p28      # userdata: check the number
   adb reboot
   ```

   Check that the two names point to those numbers before writing. Compare
   what you wrote with `md5sum` before rebooting: TWRP 3.0.2 may mount
   `/data` again during the write.
2. **First boot.** The tablet starts the postmarketOS text console. Over
   USB the computer gets an address on 172.16.42.x and
   `ssh user@172.16.42.1` works (password set when the image was built).
3. **Cheip OS.** On the tablet, add the libraries the shell needs (with
   the tablet on Wi-Fi, or with the packages copied from the computer):

   ```sh
   sudo apk add libinput gstreamer gst-plugins-base doas bluez iio-sensor-proxy
   ```

   Then on the computer, with the aarch64 `cheip-shell` package of a
   release (in the release's `dist-cheip-os-ota.tar`, under `aarch64/`):

   ```sh
   sh devices/samsung-gt5note10wifi/deploy.sh cheip-shell-0.6.42-r0.apk
   ```

   The welcome screen of Cheip OS appears within a few seconds and comes
   back at every start. A newer release goes on the same way.

Back to the text console: `sudo systemctl disable --now cheip-shell`.

## What works

Display, GPU, touch, Wi-Fi (scan; connecting not tried yet), Bluetooth,
battery level, USB networking, power and volume keys, the cover sensor.

Missing:

- **Sound.** It needs the modem's DSP. The service that serves its
  firmware (`rmtfs`) writes the stock `modemst1`/`modemst2`/`fsg`
  partitions, so it does not run. The plan is to serve copies kept in
  files instead.
- **S Pen.** It needs a device tree with the Wacom W9000-series digitizer
  on I2C (`wacom_w9000` in mainline).
- **Charging status** (the battery reads "Unknown"), rotation (the
  sensor is there, untested in the shell), camera and suspend.
- **Updates over the air.** The shell's files are not an apk package on
  this base yet; run `deploy.sh` again for a new release.

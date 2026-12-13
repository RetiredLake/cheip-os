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

## Sound without the modem

The mainline device tree plays sound through QDSP6, a DSP inside the
modem. The modem only starts with `rmtfs`, which writes the stock
`modemst1`/`modemst2`/`fsg` partitions. MSM8916 can also drive its audio
interfaces (LPASS) from Linux directly, as the DragonBoard 410c does, so
`files/dtb-sound-lpass.py` turns the sound card into that kind:

- Quaternary MI2S → MAX98357A amplifier: the speaker (card device 2);
- Primary MI2S → PM8916 codec: headphones and earpiece (device 0);
- Tertiary MI2S ← PM8916 codec: the microphones (device 1).

`files/cheip-dtb-gt5note10wifi` converts `/boot/msm8916-samsung-gt510.dtb`
(the tree lk2nd starts) and keeps the stock one as `.orig`. An apk commit
hook runs it again after every package change, since a kernel update copies
the stock tree back. `files/asound.conf` makes the speaker the default
output, with a software "Master" volume (the amplifier has none), which the
shell's volume keys and slider set.

## Touch and keys

- **Controller layout.** The Atmel mXT1664T's stored configuration
  (`0209_BR#2`) uses 28 of its X lines and puts the touch keys on line 28.
  Samsung's kernel rewrites it at every boot: 31 × 45 lines
  (`mxts,tsp_coord` in Samsung's P550 device tree) and the keys on line 31.
  With 28 lines the left tenth of the screen got no touches and Back and
  Recents sent nothing. `files/cheip-touch-gt5note10wifi` (a systemd
  service, before the shell) sets the same two values, in the controller's
  RAM only: nothing is saved to it, and a power cycle brings its own
  configuration back.
- **Calibration.** Positions come out turned 180 degrees (TWRP shows the
  same). `files/90-cheip-gt5note10wifi.rules` maps them back in libinput,
  with a matrix fitted from taps on nine targets: every tap within 9 px,
  every edge reachable but the top 9 px.
- **Home** reaches Linux as `KEY_HOMEPAGE`; the shell's Home (go home,
  wake the screen) is `KEY_HOME`. `files/61-cheip-gt5note10wifi.hwdb`
  remaps it.
- **Checking touch**: `tools/touch-trace.py` draws a line wherever a finger
  goes, mapped the way libinput maps it for the shell (stop the shell
  first; it ends by itself after 100 s).

## S Pen

The digitizer is a Wacom "G5SP" at 0x56 on I2C bus 78b7000, which the
SM-T550's mainline tree leaves off (that tablet has no pen):
`files/dtb-spen.py` turns the bus on, through the same hook as the sound.
It speaks Samsung's own protocol, not the one of Linux's `wacom_i2c`
driver (that one is not in the kernel either):

- query: write `0x2a`, read 9 bytes: `0f`, x max 14745, y max 19660,
  pressure max 2047 (16 bit, big end), firmware (`06 56`);
- report, while its interrupt line (GPIO 49) is high: 12 bytes, status
  (`0x80` in range, `0x10` tip down), x, y, pressure, hover height.

GPIO 17 powers it; GPIO 106 is its firmware update line and is held low.
`files/cheip-spen-gt5note10wifi` (a service) reads it and gives the pen
as a touchscreen of its own ("S Pen", uinput): the tip down is a touch,
so the shell takes it like a finger. Its axes run as the screen's, no
calibration. While the pen is in range the touchscreen is held
(EVIOCGRAB), so a hand resting on the glass does not touch. Hover,
pressure and the side button are not used yet.

## Front camera

The front camera is a SiliconFile SR200PC20M: 2 Mpx with its own image
processor, YUV over one MIPI lane, on the camera I2C bus (CCI) at 0x20
(chip id 0xb4). From Samsung's own tree: CSI PHY 1, MCLK1 on GPIO 27,
reset GPIO 28, standby GPIO 32, supplies switched by GPIOs 120 (I/O), 16
(analog) and 33 (core; 16 and 33 are shared with the rear camera). Mainline
has no driver for it, so this folder has one:

- `camera/sr200pc20/`: the driver, a module. It only plays Samsung's
  register lists for the Tab A (GPL, from Samsung's kernel source;
  `gen-regs.py` takes them out): 800x600 and 1600x1200, UYVY, 50 or 60 Hz
  mains (V4L2 power line control, 60 by default). The sensor runs its own
  exposure and white balance. Built for the tablet's kernel by
  `.github/workflows/p550-camera.yml` (the kernel's own source tag and
  config, `camera/kernel-6.12.1-msm8916.config`; it stops if the config
  drifts).
- `files/dtb-camera.py`: the sensor, its supplies and pins, and its link to
  the camera blocks (camss, CCI) in the device tree, through the same hook
  as the sound and the S Pen.
- `camera/libcamera/`: libcamera 0.8.0's simple pipeline asks every sensor
  for raw-sensor timing in `configure()` and refuses those without a Bayer
  format, so it lists this camera but cannot start it. The patch falls back
  to the sensor's size for them; `.github/workflows/p550-libcamera.yml`
  builds Alpine's own package with it (0.8.0-r102). To be sent upstream.

The Camera app needs a shell fix too (branch `camera-yuv-sensors`): such a
sensor gives YUV at its own sizes, which the app now converts and scales.
Preview runs at about 12 fps.

To install, with the two CI artifacts downloaded in one folder:
`sh devices/samsung-gt5note10wifi/camera/install-camera.sh FOLDER`, then
reboot. A kernel update needs the module built again.

The rear camera (SiliconFile SR544, 5 Mpx raw, with autofocus and an OTP
memory on CSI PHY 0) has no driver yet: its settings are only in Samsung's
closed camera library.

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
3. **Cheip OS.** On the tablet, add the libraries the shell and its apps
   need (with the tablet on Wi-Fi, or with the packages copied from the
   computer). `deploy.sh` unpacks the shell's package without its
   dependencies, so they go on here; the modem's (rmtfs, ModemManager,
   qmi-utils) stay off on purpose:

   ```sh
   sudo apk add libinput gstreamer gst-plugins-base doas bluez iio-sensor-proxy \
       dtc alsa-utils python3 \
       py3-gobject3 gtk4.0 webkit2gtk-6.0 \
       gst-plugins-good gst-plugins-bad gst-libav bluez-alsa bluez-alsa-utils \
       espeak-ng mupdf-tools iw yt-dlp nodejs gnome-keyring libcap-setcap \
       py3-libgpiod py3-evdev
   ```

   The second line is the browser (Cheip Web), then media formats,
   Bluetooth audio, reading aloud, PDFs and the apps' helpers; the last
   line is for the S Pen's service.

   Then on the computer, with the aarch64 `cheip-shell` package of a
   release (in the release's `dist-cheip-os-ota.tar`, under `aarch64/`):

   ```sh
   sh devices/samsung-gt5note10wifi/deploy.sh cheip-shell-0.6.42-r0.apk
   ```

   The welcome screen of Cheip OS appears within a few seconds and comes
   back at every start. Sound starts after the next reboot (the device
   tree changes). A newer release goes on the same way.

Back to the text console: `sudo systemctl disable --now cheip-shell`.

## What works

Display, GPU, touch (every edge), the speaker, Wi-Fi (scan; connecting
not tried yet), Bluetooth, battery level, USB networking, power and volume
keys, Home, Back and Recents, the cover sensor, the browser, the S Pen.
The front camera gives pictures through libcamera (see above); the Camera
app with it is not checked yet.

The shell runs as a system service while its Wayland socket lives in
`/run/user/10000`: `deploy.sh` turns on lingering for `user`, or systemd
removes that folder when the last ssh login ends and apps (the browser)
can no longer connect.

Missing:

- **Headphones and microphones.** They are on the sound card, but the
  codec's mixer paths are not set and nothing switches to the headphones
  when they are plugged in yet.
- **Shell fixes waiting for their pull requests** (each on its own branch
  of the fork, tried together on `p550-shell-test`): Back in the setup
  screens, the Home key from anywhere and on the lock screen, no gesture
  bar with hardware keys, no flashlight without a flash, bigger tablet
  icons that open only on the icon, the plugged-in state, the I2C
  scan that held the accelerometer's bus (no auto-rotate) for minutes
  after each start, radios turned on in airplane mode staying on, and
  cameras with their own image processor.
- **Charging status.** The MAX77849's fuel gauge works; its charger has
  no mainline driver (the PMIC's own charger is off in Samsung's tree
  too), so the battery reads "Unknown". The shell fix above shows
  plugged in from the PMIC's USB detection.
- **Rear camera** (SR544, see above), **Android** apps and suspend.
- **Updates over the air.** The shell's files are not an apk package on
  this base yet; run `deploy.sh` again for a new release.

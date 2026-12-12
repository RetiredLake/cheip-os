#!/bin/sh
# apk commit hook (SM-P550): after a package change that may have
# regenerated /boot, put sound without the modem DSP back in the device
# tree (cheip-dtb-gt5note10wifi).
[ "$1" = post-commit ] || exit 0
/usr/libexec/cheip/cheip-dtb-gt5note10wifi
exit 0

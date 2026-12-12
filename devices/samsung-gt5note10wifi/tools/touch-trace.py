#!/usr/bin/env python3
"""Touch test for a port: draws a line wherever a finger goes.

Reads the touchscreen's own events and maps them the way libinput maps
them for the shell: positions from 0 to 1 over the device's range, then the
udev calibration (LIBINPUT_CALIBRATION_MATRIX), if the device has one.
(`libinput debug-events` is no help here: it prints positions without the
calibration.) Drawn on /dev/fb0, the console framebuffer, so the shell must
be stopped first. Run as root:

    systemctl stop cheip-shell
    python3 touch-trace.py [/dev/input/eventN] [seconds]
    systemctl start cheip-shell

On the screen: a grid every 64 px and five crosses (10% in from each
corner, and the centre). Each finger draws in its own colour. Touch the
blue box in the top-right corner to clear. It ends by itself after the
given seconds (default 100).
"""
import fcntl
import mmap
import os
import struct
import subprocess
import sys
import time

DEV = sys.argv[1] if len(sys.argv) > 1 else "/dev/input/event4"
SECS = float(sys.argv[2]) if len(sys.argv) > 2 else 100

W, H = (int(v) for v in open("/sys/class/graphics/fb0/virtual_size").read().split(","))
STRIDE = int(open("/sys/class/graphics/fb0/stride").read())
fbfd = os.open("/dev/fb0", os.O_RDWR)
fb = mmap.mmap(fbfd, STRIDE * H)

BG, GRID, CROSS, BOX = b"\x18\x18\x18\x00", b"\x40\x40\x40\x00", b"\xff\xff\xff\x00", b"\xc0\x60\x30\x00"
# one colour per finger (BGRX): red, green, blue, yellow, magenta, cyan
FINGER = [b"\x40\x40\xff\x00", b"\x40\xff\x40\x00", b"\xff\x80\x40\x00", b"\x40\xff\xff\x00", b"\xff\x40\xff\x00", b"\xff\xff\x40\x00"]
CLEAR = (W - 96, 0, W, 64)

ABS_X_MT, ABS_Y_MT, ABS_SLOT, ABS_TRACK = 0x35, 0x36, 0x2F, 0x39
fd = os.open(DEV, os.O_RDONLY)


def absinfo(code):
    buf = bytearray(24)
    fcntl.ioctl(fd, (2 << 30) | (24 << 16) | (0x45 << 8) | (0x40 + code), buf)
    return struct.unpack("6i", buf)[1:3]


(XMIN, XMAX), (YMIN, YMAX) = absinfo(ABS_X_MT), absinfo(ABS_Y_MT)
# the calibration libinput uses, from udev
M = [1, 0, 0, 0, 1, 0]
props = subprocess.run(["udevadm", "info", "--query=property", "--name", DEV], capture_output=True, text=True).stdout
for p in props.splitlines():
    if p.startswith("LIBINPUT_CALIBRATION_MATRIX="):
        M = [float(v) for v in p.split("=", 1)[1].split()]


def to_screen(rx, ry):
    x = (rx - XMIN) / (XMAX - XMIN)
    y = (ry - YMIN) / (YMAX - YMIN)
    return round((M[0] * x + M[1] * y + M[2]) * W), round((M[3] * x + M[4] * y + M[5]) * H)


def rect(x0, y0, x1, y1, c):
    x0, y0, x1, y1 = max(0, x0), max(0, y0), min(W, x1), min(H, y1)
    if x0 >= x1:
        return
    row = c * (x1 - x0)
    for y in range(y0, y1):
        o = y * STRIDE + x0 * 4
        fb[o:o + len(row)] = row


def dot(x, y, c, r=2):
    rect(x - r, y - r, x + r + 1, y + r + 1, c)


def line(x0, y0, x1, y1, c):
    n = max(abs(x1 - x0), abs(y1 - y0), 1)
    for i in range(n + 1):
        dot(round(x0 + (x1 - x0) * i / n), round(y0 + (y1 - y0) * i / n), c)


def background():
    rect(0, 0, W, H, BG)
    for x in range(0, W, 64):
        rect(x, 0, x + 1, H, GRID)
    for y in range(0, H, 64):
        rect(0, y, W, y + 1, GRID)
    for cx, cy in ((0.1, 0.1), (0.9, 0.1), (0.1, 0.9), (0.9, 0.9), (0.5, 0.5)):
        x, y = round(cx * W), round(cy * H)
        rect(x - 20, y - 1, x + 21, y + 2, CROSS)
        rect(x - 1, y - 20, x + 2, y + 21, CROSS)
    rect(*CLEAR, BOX)


background()
print(f"range x {XMIN}..{XMAX} y {YMIN}..{YMAX}, matrix {M}", flush=True)
slot = 0
raw = {}      # slot -> [x, y] raw, as the kernel reports them
active = set()
last = {}     # slot -> screen point of the previous frame
fresh = set()
os.set_blocking(fd, False)
end = time.time() + SECS
try:
    while time.time() < end:
        try:
            data = os.read(fd, 24 * 64)
        except BlockingIOError:
            time.sleep(0.005)
            continue
        for i in range(0, len(data), 24):
            _, _, t, c, v = struct.unpack("qqHHi", data[i:i + 24])
            if t == 3:
                if c == ABS_SLOT:
                    slot = v
                elif c == ABS_TRACK:
                    if v < 0:
                        active.discard(slot)
                        last.pop(slot, None)
                    else:
                        active.add(slot)
                        fresh.add(slot)
                elif c == ABS_X_MT:
                    raw.setdefault(slot, [0, 0])[0] = v
                elif c == ABS_Y_MT:
                    raw.setdefault(slot, [0, 0])[1] = v
            elif t == 0 and c == 0:
                for s in sorted(active):
                    if s not in raw:
                        continue
                    x, y = to_screen(*raw[s])
                    col = FINGER[s % len(FINGER)]
                    if s in fresh and CLEAR[0] <= x < CLEAR[2] and CLEAR[1] <= y < CLEAR[3]:
                        background()
                        last.clear()
                    elif s in last:
                        line(*last[s], x, y, col)
                        last[s] = (x, y)
                    else:
                        dot(x, y, col, 5)
                        last[s] = (x, y)
                    if s in fresh:
                        print(f"down {s}: raw {raw[s][0]},{raw[s][1]} -> screen {x},{y}", flush=True)
                fresh.clear()
finally:
    rect(0, 0, W, H, b"\x00\x00\x00\x00")

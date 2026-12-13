#!/usr/bin/python3 -I
# SPDX-License-Identifier: GPL-2.0-only
# sr544-regs.py LIB OUT: the SR544's register lists for sr544.ko, taken from
# Samsung's camera library for the Galaxy Tab A 9.7 (libmmcamera_sr544.so,
# 32-bit ARM, in /system/vendor/lib of its Android firmware or of a ROM made
# from it). The lists are Samsung's, so they are not in this repository: each
# owner takes them from their own copy, into /lib/firmware/sr544.bin.
#
# In the library each list is described by { pointer, count, address type,
# data type, delay } and holds entries of { u16 register, u16 value,
# u32 delay (ms), u32 data type }. The longest is the setup at power on;
# those that set the output size (registers 0x0110, 0x0112) are the modes.
#
# OUT: "SR544RL" 0x01, u16 number of lists, u16 0, then each list as
# u16 width, u16 height (0, 0: the setup), u32 count, count x { u16 register,
# u16 value }; register 0xffff is a pause of value ms. Little endian.
import struct
import sys

PAUSE = 0xFFFF
REL_ARM_RELATIVE = 23

lib, out = sys.argv[1:3]
b = open(lib, "rb").read()
if b[:4] != b"\x7fELF" or b[4] != 1 or struct.unpack_from("<H", b, 18)[0] != 40:
    sys.exit("sr544-regs: %s is not a 32-bit ARM library" % lib)

shoff, = struct.unpack_from("<I", b, 0x20)
shentsize, shnum, shstrndx = struct.unpack_from("<HHH", b, 0x2E)
raw = [struct.unpack_from("<10I", b, shoff + i * shentsize) for i in range(shnum)]
names = raw[shstrndx][4]
secs = {}
for sh in raw:
    n = b[names + sh[0]:b.index(b"\0", names + sh[0])].decode()
    secs[n] = dict(type=sh[1], addr=sh[3], off=sh[4], size=sh[5])
if ".data" not in secs or ".rel.dyn" not in secs:
    sys.exit("sr544-regs: no .data or .rel.dyn in %s" % lib)
data = secs[".data"]


def in_data(v, n=1):
    return data["addr"] <= v and v + n <= data["addr"] + data["size"]


def word(v):
    return struct.unpack_from("<I", b, data["off"] + v - data["addr"])[0]


# the words of .data that hold addresses
rel = secs[".rel.dyn"]
pointers = set()
for i in range(0, rel["size"], 8):
    where, info = struct.unpack_from("<II", b, rel["off"] + i)
    if info & 0xFF == REL_ARM_RELATIVE and in_data(where, 4):
        pointers.add(where)

lists = {}
for at in sorted(pointers):
    p, count = word(at), word(at + 4) if in_data(at + 4, 16) else 0
    if not (0 < count < 8192 and in_data(p, 12 * count)):
        continue
    addr_type, data_type, delay = word(at + 8), word(at + 12), word(at + 16)
    if addr_type != 2 or data_type not in (1, 2) or delay > 1000:
        continue
    entries = []
    for i in range(count):
        reg, val, d, t = struct.unpack_from("<HHII", b, data["off"] + p - data["addr"] + 12 * i)
        if d > 1000 or t > 4:
            break
        entries.append((reg, val))
        if d:
            entries.append((PAUSE, d))
    else:
        if delay:
            entries.append((PAUSE, delay))
        lists[p] = entries

if not lists:
    sys.exit("sr544-regs: no register lists in %s" % lib)
setup = max(lists.values(), key=len)
if len(setup) < 500:
    sys.exit("sr544-regs: no setup list in %s" % lib)
modes = {}
for entries in lists.values():
    if entries is setup:
        continue
    regs = dict(entries)
    if 0x0110 in regs and 0x0112 in regs:
        modes.setdefault((regs[0x0110], regs[0x0112]), entries)
if not modes:
    sys.exit("sr544-regs: no mode lists in %s" % lib)

blob = b"SR544RL\x01" + struct.pack("<HH", 1 + len(modes), 0)
for (w, h), entries in [((0, 0), setup)] + sorted(modes.items(), reverse=True):
    blob += struct.pack("<HHI", w, h, len(entries))
    blob += b"".join(struct.pack("<HH", r, v) for r, v in entries)
open(out, "wb").write(blob)
print("sr544-regs: setup of %d writes, modes %s -> %s" % (
    len(setup), ", ".join("%dx%d" % m for m in sorted(modes, reverse=True)), out))

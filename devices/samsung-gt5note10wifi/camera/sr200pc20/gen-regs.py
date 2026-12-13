#!/usr/bin/python3 -I
# Makes sr200pc20_regs.h from Samsung's register lists for the Galaxy Tab A
# (GPL-2.0, from Samsung's kernel source for the SM-T550/SM-P550:
# drivers/media/platform/msm/camera_v2/sensor/sr200pc20_yuv.h, "MODEL NO.:
# GTA_S/L", MSM8916, MCLK 26 MHz).
#
#   gen-regs.py sr200pc20_yuv.h > sr200pc20_regs.h
#
# Takes only the lists the driver uses. Sections under
# CONFIG_MACH_GT5NOTE10_KOR_OPEN (the Korean model's video call lists) are
# left out, as Samsung's build for every other model does.
import re
import sys

WANT = {
    "sr200pc20_Init_Reg_50hz": "sr200pc20_init_50hz",
    "sr200pc20_Init_Reg_60hz": "sr200pc20_init_60hz",
    "sr200pc20_800x600_Preview_for_Return_50hz": "sr200pc20_800x600_50hz",
    "sr200pc20_800x600_Preview_for_Return_60hz": "sr200pc20_800x600_60hz",
    "sr200pc20_Capture": "sr200pc20_1600x1200",
    "sr200pc20_stop_stream": "sr200pc20_stop",
}

lines = open(sys.argv[1], encoding="latin-1").read().splitlines()
# drop what the preprocessor would (no CONFIG_ symbol is defined here)
kept, stack = [], []
for l in lines:
    s = l.strip()
    if s.startswith("#if"):
        stack.append(not (s.startswith("#if 0") or "defined(" in s or s.startswith("#ifdef")) or s.startswith("#ifndef"))
        continue
    if s.startswith("#else"):
        stack[-1] = not stack[-1]
        continue
    if s.startswith("#endif"):
        stack.pop()
        continue
    if all(stack):
        kept.append(l)
src = "\n".join(kept)
src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
src = re.sub(r"//[^\n]*", "", src)

tables = {}
for m in re.finditer(r"struct\s+msm_camera_i2c_reg_conf\s+(\w+)\s*\[\]\s*=\s*\{(.*?)\};", src, re.S):
    name, body = m.group(1), m.group(2)
    if name in WANT:
        pairs = re.findall(r"\{\s*(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*,?\s*\}", body)
        tables[name] = [(int(a, 16), int(b, 16)) for a, b in pairs]
missing = set(WANT) - set(tables)
if missing:
    sys.exit("gen-regs: not found: " + ", ".join(sorted(missing)))

out = sys.stdout
out.write("""/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * SiliconFile SR200PC20M register lists of the Galaxy Tab A 9.7 (SM-T550,
 * SM-P550), made by gen-regs.py from Samsung's kernel source
 * (drivers/media/platform/msm/camera_v2/sensor/sr200pc20_yuv.h).
 *
 * Copyright (c) 2011-2013, The Linux Foundation. All rights reserved.
 * Register settings by Samsung Electronics.
 *
 * Each entry is a register and its value; register 0x03 selects the page.
 * An entry with register 0xff is a pause of value x 10 ms.
 */
#ifndef SR200PC20_REGS_H
#define SR200PC20_REGS_H

struct sr200pc20_reg {
	u8 reg;
	u8 val;
};
""")
for name, cname in WANT.items():
    t = tables[name]
    out.write("\n/* %s: %d entries */\nstatic const struct sr200pc20_reg %s[] = {\n" % (name, len(t), cname))
    for i in range(0, len(t), 4):
        out.write("\t" + " ".join("{ 0x%02x, 0x%02x }," % p for p in t[i:i + 4]) + "\n")
    out.write("};\n")
out.write("\n#endif\n")

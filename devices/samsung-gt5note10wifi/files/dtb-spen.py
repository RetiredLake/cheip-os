#!/usr/bin/python3 -I
# Galaxy Tab A 9.7 with S Pen (SM-P550): the S Pen's I2C bus in the device
# tree. The mainline tree is the SM-T550's, which has no pen: its I2C bus
# 78b7000 (BLSP1 QUP 2, pins 10 and 11) is disabled. On the P550 the Wacom
# digitizer sits there at 0x56 (Samsung's own tree: wacom_g5sp_i2c@56). The
# bus is all this turns on; cheip-spen-gt5note10wifi powers and reads the
# digitizer from userspace.
#
#   dtb-spen.py IN.dts OUT.dts
# exit 0: OUT written with the bus on; 3: already on, nothing written
import re
import sys

src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()
m = re.search(r"\n([ \t]*)i2c@78b7000 \{\n", s)
if not m:
    sys.exit("dtb-spen: no i2c@78b7000 node")
end = s.index("\n" + m.group(1) + "};", m.end())
node = s[m.end():end]
if 'compatible = "qcom,i2c-qup-v2.2.1";' not in node:
    sys.exit("dtb-spen: i2c@78b7000 is not a QUP I2C controller")
st = re.search(r'\n([ \t]*)status = "([a-z]+)";', node)
if st and st.group(2) == "okay":
    sys.exit(3)
if not st or st.group(2) != "disabled":
    sys.exit("dtb-spen: unexpected status in i2c@78b7000")
node = node.replace(st.group(0), "\n" + st.group(1) + 'status = "okay";', 1)
open(dst, "w").write(s[:m.end()] + node + s[end:])
print("dtb-spen: I2C bus 78b7000 on (S Pen)")

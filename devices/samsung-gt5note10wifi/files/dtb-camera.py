#!/usr/bin/python3 -I
# Galaxy Tab A 9.7 (SM-P550, SM-T550): the front camera in the device tree.
# The mainline tree has the camera blocks (camss, cci) but no sensor. From
# Samsung's own tree (qcom,camera@2, sensor "sr200pc20"):
#   CSI PHY 1, one data lane; CCI master 0; MCLK1 on GPIO 27;
#   RESET GPIO 28, STBY GPIO 32 (high: running);
#   supplies switched by GPIOs: VIO 120, VANA 16, VDIG 33 (VANA and VDIG
#   shared with the rear camera).
# The sensor is at 0x20 on the camera I2C bus (CCI), driven by sr200pc20.ko.
#
#   dtb-camera.py IN.dts OUT.dts
# exit 0: OUT written; 3: already there, nothing written
import re
import sys

GCC_CAMSS_MCLK1_CLK = 91
MCLK = 23880000		# the GCC rate nearest Samsung's 26 MHz

src, dst = sys.argv[1], sys.argv[2]
s = open(src).read()
if "siliconfile,sr200pc20" in s:
    sys.exit(3)


def node(name, within=(0, None)):
    """(start of body, end: the closing line's newline, indent) of a node."""
    lo, hi = within
    m = re.compile(r"\n([ \t]*)" + re.escape(name) + r" \{\n").search(s, lo, hi if hi else len(s))
    if not m:
        sys.exit("dtb-camera: no node " + name)
    end = s.index("\n" + m.group(1) + "};", m.end())
    return m.end(), end, m.group(1)


def own_phandle(span):
    start, end, ind = span
    for line in s[start:end].split("\n"):
        if line.startswith(ind + "\t") and not line.startswith(ind + "\t\t"):
            if line.rstrip().endswith("{"):
                break
            m = re.match(r"\s*phandle = <(0x[0-9a-f]+)>;", line)
            if m:
                return int(m.group(1), 16)
    sys.exit("dtb-camera: no phandle in a node")


tlmm = node("pinctrl@1000000")
gcc = node("clock-controller@1800000")
cci = node("cci@1b0c000")
cci_bus = node("i2c-bus@0", (cci[0], cci[1]))
camss = node("camss@1b0ac00")
port1 = node("port@1", (camss[0], camss[1]))
TLMM, GCC = own_phandle(tlmm), own_phandle(gcc)

top = max(int(x, 16) for x in re.findall(r"phandle = <(0x[0-9a-f]+)>;", s))
PINS, VIO, VANA, VDIG, SENS_EP, CSI_EP = range(top + 1, top + 7)


def block(ind, text):
    return "".join("\n" + (ind + l if l else "") for l in text.strip("\n").split("\n"))


edits = []  # (position, length replaced, new text)

edits.append((tlmm[1], 0, block(tlmm[2] + "\t", """
camera-front-sr200pc20-state {
	phandle = <%d>;

	mclk1-pins {
		pins = "gpio27";
		function = "cam_mclk1";
		drive-strength = <16>;
		bias-disable;
	};

	ctrl-pins {
		pins = "gpio28", "gpio32";
		function = "gpio";
		drive-strength = <2>;
		bias-disable;
	};
};""" % PINS)))


def status_okay(span):
    m = re.compile(r'\n' + span[2] + r'\tstatus = "disabled";').search(s, span[0], span[1])
    if not m:
        sys.exit("dtb-camera: a camera block is not disabled as expected")
    edits.append((m.start(), len(m.group(0)), "\n" + span[2] + '\tstatus = "okay";'))


status_okay(cci)
status_okay(camss)

edits.append((cci_bus[1], 0, block(cci_bus[2] + "\t", """

camera@20 {
	compatible = "siliconfile,sr200pc20";
	reg = <0x20>;
	clocks = <%(gcc)d %(clk)d>;
	assigned-clocks = <%(gcc)d %(clk)d>;
	assigned-clock-rates = <%(mclk)d>;
	vddio-supply = <%(vio)d>;
	avdd-supply = <%(vana)d>;
	dvdd-supply = <%(vdig)d>;
	reset-gpios = <%(tlmm)d 28 1>;
	enable-gpios = <%(tlmm)d 32 0>;
	pinctrl-names = "default";
	pinctrl-0 = <%(pins)d>;
	orientation = <0>;
	rotation = <270>;

	port {
		endpoint {
			data-lanes = <1>;
			link-frequencies = /bits/ 64 <%(link)d>;
			remote-endpoint = <%(csi)d>;
			phandle = <%(sens)d>;
		};
	};
};""" % dict(gcc=GCC, clk=GCC_CAMSS_MCLK1_CLK, mclk=MCLK, vio=VIO, vana=VANA,
             vdig=VDIG, tlmm=TLMM, pins=PINS, link=MCLK * 8, csi=CSI_EP,
             sens=SENS_EP))))

edits.append((port1[1], 0, block(port1[2] + "\t", """

endpoint {
	clock-lanes = <1>;
	data-lanes = <0>;
	remote-endpoint = <%d>;
	phandle = <%d>;
};""" % (SENS_EP, CSI_EP))))

# the supplies, at the end of the root node
root_end = s.rindex("\n};")
regs = ""
for name, uv, gpio, ph in (("vio", 1800000, 120, VIO), ("vana", 2800000, 16, VANA),
                           ("vdig", 1200000, 33, VDIG)):
    regs += block("\t", """

cam-%(n)s-regulator {
	compatible = "regulator-fixed";
	regulator-name = "cam_%(n)s";
	regulator-min-microvolt = <%(uv)d>;
	regulator-max-microvolt = <%(uv)d>;
	gpio = <%(tlmm)d %(gpio)d 0>;
	enable-active-high;
	startup-delay-us = <1000>;
	phandle = <%(ph)d>;
};""" % dict(n=name, uv=uv, tlmm=TLMM, gpio=gpio, ph=ph))
edits.append((root_end, 0, regs))

for pos, n, text in sorted(edits, key=lambda e: e[0], reverse=True):
    s = s[:pos] + text + s[pos + n:]
open(dst, "w").write(s)
print("dtb-camera: front camera (SR200PC20) on CCI 0x20, CSI PHY 1")

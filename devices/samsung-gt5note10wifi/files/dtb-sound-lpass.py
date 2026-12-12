#!/usr/bin/env python3
"""Sound without the modem DSP on the Galaxy Tab A 9.7 (SM-P550/T550).

The mainline device tree (msm8916-samsung-gt510) plays sound through QDSP6
in the modem, which only starts with rmtfs, and rmtfs writes the stock
modemst1/modemst2/fsg partitions. MSM8916 can also drive its audio
interfaces (LPASS) from Linux directly, as the DragonBoard 410c does. This
rewrites the decompiled device tree that way:

- the sound card becomes qcom,apq8016-sbc-sndcard, without the DSP's
  front ends and routing;
- its three links keep their codecs (Primary MI2S: headphones and earpiece
  through the PM8916 codec; Tertiary MI2S: microphones; Quaternary MI2S:
  the speaker amplifier, MAX98357A) and get LPASS ports as CPU side;
- the LPASS controller, "reserved" for the DSP until now, is enabled.

    dtb-sound-lpass.py IN.dts OUT.dts     (dtc -I dtb -O dts, then back)
"""
import re
import sys

MI2S = {"Primary MI2S": 0, "Tertiary MI2S": 2, "Quaternary MI2S": 3}

lines = open(sys.argv[1]).read().split("\n")


def node_span(start_re):
    """(first, last) line index of the node whose header matches."""
    for i, l in enumerate(lines):
        if re.match(start_re, l):
            depth = 0
            for j in range(i, len(lines)):
                depth += lines[j].count("{") - lines[j].count("}")
                if depth == 0:
                    return i, j
    sys.exit(f"node not found: {start_re}")


used = [int(m, 16) for m in re.findall(r"phandle = <(0x[0-9a-f]+)>;", "\n".join(lines))]
lpass_ph = max(used) + 1

# 1. LPASS controller: enabled, with a phandle the sound card can point to
a, b = node_span(r"\s*audio-controller@7708000 \{")
block = lines[a:b + 1]
if not any('compatible = "qcom,apq8016-lpass-cpu"' in l for l in block):
    sys.exit("audio-controller@7708000 is not the APQ8016 LPASS")
done = False
for k in range(a, b + 1):
    if re.match(r'\s*status = "reserved";', lines[k]) and lines[k].count("\t") == lines[a].count("\t") + 1:
        lines[k] = lines[k].replace('"reserved"', '"okay"')
        done = True
if not done:
    sys.exit("LPASS: no status = reserved at its top level")
if any(re.match(r"\s*phandle = ", lines[k]) and lines[k].count("\t") == lines[a].count("\t") + 1 for k in range(a, b + 1)):
    sys.exit("LPASS already has a phandle: nothing to do here by hand")
ind = "\t" * (lines[a].count("\t") + 1)
lines.insert(a + 1, f"{ind}phandle = <{lpass_ph:#x}>;")

# 2. Sound card
a, b = node_span(r"\s*sound@7702000 \{")
ind = "\t" * (lines[a].count("\t") + 1)
out = []
k = a
while k <= b:
    l = lines[k]
    top = l.count("\t") == lines[a].count("\t") + 1
    if top and re.match(r'\s*compatible = "qcom,msm8916-qdsp6-sndcard";', l):
        out.append(f'{ind}compatible = "qcom,apq8016-sbc-sndcard";')
        k += 1
        continue
    if top and re.match(r"\s*frontend\d+-dai-link \{", l):
        # the DSP's own streams: gone
        depth = 0
        while True:
            depth += lines[k].count("{") - lines[k].count("}")
            k += 1
            if depth == 0:
                break
        continue
    m = re.match(r"\s*backend\d+-dai-link \{", l) if top else None
    if m:
        # one link: find its name, then rewrite cpu, drop platform
        depth, j = 0, k
        while True:
            depth += lines[j].count("{") - lines[j].count("}")
            if depth == 0:
                break
            j += 1
        link = lines[k:j + 1]
        name = next((re.search(r'link-name = "([^"]+)"', x).group(1) for x in link if "link-name" in x), None)
        if name not in MI2S:
            sys.exit(f"unknown link {name}")
        new, i = [], 0
        while i < len(link):
            x = link[i]
            if re.match(r"\s*platform \{", x):
                d = 0
                while True:
                    d += link[i].count("{") - link[i].count("}")
                    i += 1
                    if d == 0:
                        break
                continue
            new.append(x)
            if re.match(r"\s*cpu \{", x):
                i += 1
                while not re.match(r"\s*\};", link[i]):
                    if "sound-dai" in link[i]:
                        new.append(re.sub(r"<[^>]*>", f"<{lpass_ph:#x} {MI2S[name]:#x}>", link[i]))
                    else:
                        new.append(link[i])
                    i += 1
                continue
            i += 1
        out.extend(new)
        k = j + 1
        continue
    out.append(l)
    k += 1
lines[a:b + 1] = out

text = "\n".join(lines)
if "qcom,msm8916-qdsp6-sndcard" in text:
    sys.exit("the DSP sound card is still there")
open(sys.argv[2], "w").write(text)
print(f"LPASS phandle {lpass_ph:#x}; links: " + ", ".join(f"{n} -> MI2S {v}" for n, v in MI2S.items()))

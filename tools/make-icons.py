#!/usr/bin/env python3
"""Makes assets/fonts/lucide.ttf and src/ui/icons.h with only the icons the app uses.

Usage, from the repository root: python3 tools/make-icons.py <unpacked lucide-static package>
Needs fonttools."""
import json
import sys

from fontTools import subset
from fontTools.ttLib import TTFont

NAMES = """monitor-up monitor-down mic volume-2 play square pencil trash-2 eye maximize-2 x sun-moon
check copy ellipsis plus arrow-right triangle-alert chevron-down chevron-right refresh-cw minimize-2
power zap settings-2 info mouse-pointer-2 radio folder-open palette undo-2 minus picture-in-picture-2""".split()

src = sys.argv[1] + "/font/"
codepoints = json.load(open(src + "codepoints.json"))
font = TTFont(src + "lucide.ttf")
for table in ("GSUB", "GPOS"):  # ligatures, not used here
    if table in font:
        del font[table]
s = subset.Subsetter()
s.populate(unicodes=[codepoints[n] for n in NAMES])
s.subset(font)
font.save("assets/fonts/lucide.ttf")

with open("src/ui/icons.h", "w") as f:
    f.write("// Made by tools/make-icons.py from Lucide (ISC licence). Don't edit.\n#pragma once\n\nnamespace icon {\n")
    for n in NAMES:
        utf8 = "".join("\\x%02x" % b for b in chr(codepoints[n]).encode())
        f.write('inline constexpr const char* %s = "%s";\n' % (n.replace("-2", "").replace("-", "_"), utf8))
    f.write("}  // namespace icon\n")

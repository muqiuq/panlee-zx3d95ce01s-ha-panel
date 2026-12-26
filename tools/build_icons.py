"""Builds assets/mdi.ttf and assets/mdi.txt, the icons of the tiles (Material Design Icons, as in Home Assistant).

Only needed to update the icon set; the results are in git. Needs fonttools and two npm packages:

    npm pack @mdi/font @mdi/svg       # then unpack both .tgz files
    pip install fonttools
    python3 tools/build_icons.py <font package>/fonts/materialdesignicons-webfont.ttf <svg package>/meta.json

mdi.ttf  the outlines, without everything that only desktop programs need
mdi.txt  line n (from 1) describes the character U+F0000 + n: "name", then maybe ",search word" (several times) and
         ",#categories", one character for each: code 0x30 + number of the category. Empty if there is no such icon.
         Line 0 lists the categories: ",category|category|..."
"""
import json
import os
import sys

from fontTools import subset

FIRST = 0xF0000

font_path, meta_path = sys.argv[1:]
assets = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "assets")
os.makedirs(assets, exist_ok=True)

icons = {int(i["codepoint"], 16): i for i in json.load(open(meta_path, encoding="utf-8"))}

options = subset.Options()
options.hinting = False
options.glyph_names = False
options.layout_features = []
options.name_IDs = []
options.notdef_outline = False
options.drop_tables += ["GSUB", "GPOS", "GDEF"]
font = subset.load_font(font_path, options)
available = font.getBestCmap()
icons = {code: icon for code, icon in icons.items() if code in available}
subsetter = subset.Subsetter(options)
subsetter.populate(unicodes=icons)
subsetter.subset(font)
subset.save_font(font, os.path.join(assets, "mdi.ttf"), options)

categories = sorted({tag for icon in icons.values() for tag in icon["tags"]})
assert FIRST not in icons and 0x30 + len(categories) < 0x7F
lines = ["," + "|".join(categories)]
for code in range(FIRST + 1, max(icons) + 1):
    icon = icons.get(code)
    # Search words that are part of the name already would only take space.
    words = [w for w in icon["aliases"] if w not in icon["name"]] if icon else []
    if icon and icon["tags"]:
        words.append("#" + "".join(chr(0x30 + categories.index(tag)) for tag in icon["tags"]))
    lines.append(",".join([icon["name"]] + words) if icon else "")
with open(os.path.join(assets, "mdi.txt"), "w", encoding="ascii", newline="\n") as f:
    f.write("\n".join(lines) + "\n")

print("%d icons, longest name %d" % (len(icons), max(len(i["name"]) for i in icons.values())))

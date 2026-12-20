"""Embed the English test menu sheets into index.html (between the TESTMENU markers).

Usage: python tools/embed_testmenu.py path/to/game_folder
The folder must have been run through tools/translate_testmode.py (so data/testmode holds the English
sheets and data/testmode/jp_original the originals). Re-run after changing the translation.
"""
import base64, hashlib, json, os, re, sys, zlib

game = sys.argv[1]
tm = os.path.join(game, "data", "testmode")
sheets = []
for n in ["testtop", "testinput", "testsound", "testSYSTEM", "testETC", "testcomm"]:
    orig = open(os.path.join(tm, "jp_original", n + ".tga"), "rb").read()
    new = open(os.path.join(tm, n + ".tga"), "rb").read()
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    packed = c.compress(new) + c.flush()
    sheets.append({"name": n + ".tga", "size": len(orig), "sha256": hashlib.sha256(orig).hexdigest(),
                   "patched": hashlib.sha256(new).hexdigest(), "psize": len(new),
                   "b64": base64.b64encode(packed).decode()})
tr_old = b"testSYSTEM.tga"          # as shipped: no trailing CRLF, the game reads one byte too far
data = {"sheets": sheets,
        "tr": {"name": "testSYSTEM.tr", "sha256": hashlib.sha256(tr_old).hexdigest(), "size": len(tr_old)}}
block = "// TESTMENU_BEGIN\nconst TESTMENU = " + json.dumps(data) + ";\n// TESTMENU_END"
p = os.path.join(os.path.dirname(__file__), "..", "index.html")
s = open(p, encoding="utf-8", newline="").read()
s = re.sub(r"// TESTMENU_BEGIN\n.*?// TESTMENU_END", lambda m: block, s, flags=re.S)
open(p, "w", encoding="utf-8", newline="").write(s)
print("embedded", len(sheets), "sheets,", sum(len(x["b64"]) for x in sheets), "base64 chars")

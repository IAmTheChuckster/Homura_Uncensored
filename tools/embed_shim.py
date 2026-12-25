#!/usr/bin/env python3
"""Put the built shim into the web patcher: release/dsound.dll and the default homura_shim.ini
(DEFAULT_INI in src/shim.c) go into index.html as base64. Run after building the DLL."""
import base64
import pathlib
import re

root = pathlib.Path(__file__).resolve().parent.parent
page = root / "index.html"

src = (root / "src" / "shim.c").read_text()
body = re.search(r"DEFAULT_INI\[\] =\s*\n(.*?\");\s*?\n", src, re.S).group(1)
ini = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', body)).encode().decode("unicode_escape").encode("ascii")

html = page.read_bytes()
for name, data in (("DLL_B64", (root / "release" / "dsound.dll").read_bytes()), ("INI_B64", ini)):
    html, n = re.subn(rb'(const ' + name.encode() + rb' = ")[A-Za-z0-9+/=]*(")',
                      lambda m: m.group(1) + base64.b64encode(data) + m.group(2), html)
    assert n == 1, name
    print(name, len(data), "bytes")
page.write_bytes(html)

#!/usr/bin/env python3
"""Turn HOMURA's green blood red.

The blood effects are DXT-compressed sprite sheets in <game>/data/Common:
hmr_efx01_m0.bin (sprays and splashes), hmr_efx04_m0.bin (bursts) and, for the blood when the
player is hit, four small green sprites in hmr_efx00_m0.bin (only that region is touched; the
dark smoke on the same sheet is left alone). Every green pixel in
those sheets is recoloured to a blood red of the same brightness; only the colour half of the
affected 4x4 blocks is re-encoded, so alpha and all other blocks stay byte-identical. White
flashes, orange explosions and rings in the same sheets are left alone.

    python tools/red_blood.py <game folder>            # recolour
    python tools/red_blood.py <game folder> --restore  # put the green back
    python tools/red_blood.py <game folder> --preview out.png   # before/after picture, no changes

Originals are kept in data/Common/green_original/. Only your own copy of the game is read or
written; nothing from it is stored in this repository. No third-party packages are needed
(needs numpy; --preview also needs Pillow).
"""
import argparse, os, shutil, struct, sys
import numpy as np

# file -> (lowest green/red ratio that still counts as blood, texture rectangles to skip,
#          optional: the only texture rectangles to touch)
# efx01's orange explosions (bottom left, x 0-150, y 195-252) have yellow cores that look "green".
# efx04 holds only blood bursts, so its olive-brown pixels (green barely below red) are taken too.
SETTINGS = {
    "hmr_efx01_m0.bin": (0.88, [(0, 192, 152, 256)]),
    "hmr_efx04_m0.bin": (0.70, []),
    # the player-hit blood: four green sprites at x 97-159, y 87-99. rlow 1.08 keeps the yellow
    # feathers and the grey smoke on the same sheet out of it; the rectangle keeps everything else out.
    "hmr_efx00_m0.bin": (1.08, [], [(92, 80, 164, 104)]),
}
FILES = list(SETTINGS)
WIDTH = 256
HEADER = 128                      # DDS header; DXT2/3/4/5 blocks are 16 bytes: 8 alpha + 8 colour

def rgb565(c):
    return ((c >> 11 & 31) * 255 / 31, (c >> 5 & 63) * 255 / 63, (c & 31) * 255 / 31)

def to565(rgb):
    r, g, b = (int(min(255, max(0, round(v)))) for v in rgb)
    return (r * 31 + 127) // 255 << 11 | (g * 63 + 127) // 255 << 5 | (b * 31 + 127) // 255

def palette(c0, c1):
    """DXT2-5 colour blocks always use the 4-colour mode"""
    p0, p1 = np.array(rgb565(c0)), np.array(rgb565(c1))
    return np.array([p0, p1, (2 * p0 + p1) / 3, (p0 + 2 * p1) / 3])

def red_weight(px, rlow):
    """0..1 per pixel: how green it is (green, olive, yellow-green, grey-olive). White, orange,
    red and blue pixels get 0, so flashes, explosions and rings in the same sheet are untouched."""
    r, g, b = px[:, 0] + 1.0, px[:, 1] + 1.0, px[:, 2] + 1.0
    wb = np.clip((g / b - 1.08) / 0.17, 0, 1)         # green clearly above blue
    wr = np.clip((g / r - rlow) / 0.10, 0, 1)         # and not below red (not orange / red)
    return wb * wr * np.clip(px[:, 1] / 20.0, 0, 1)   # ignore near-black

def to_red(px):
    """same brightness, blood red"""
    lum = px @ np.array([0.299, 0.587, 0.114])
    return np.stack([lum * 1.45, lum * 0.10, lum * 0.08], axis=1)

def encode(px):
    """fit two RGB565 endpoints to 16 colours (principal axis), return (c0, c1, indices), c0 > c1"""
    mean = px.mean(0)
    if np.ptp(px, axis=0).max() < 1:                   # flat block
        c = to565(mean)
        return c, c, 0
    w, v = np.linalg.eigh(np.cov((px - mean).T))
    axis = v[:, -1]
    t = (px - mean) @ axis
    e0, e1 = mean + axis * t.max(), mean + axis * t.min()
    c0, c1 = to565(e0), to565(e1)
    if c0 < c1:
        c0, c1 = c1, c0
    if c0 == c1:
        return c0, c1, 0
    pal = palette(c0, c1)
    idx = ((px[:, None, :] - pal[None]) ** 2).sum(2).argmin(1)
    return c0, c1, int(sum(int(i) << (2 * k) for k, i in enumerate(idx)))

def recolour(data, name):
    rlow, skip, *only = SETTINGS[name]
    out = bytearray(data)
    n = 0
    for off in range(HEADER, len(data) - 15, 16):
        blk = (off - HEADER) // 16
        bx, by = blk % (WIDTH // 4) * 4, blk // (WIDTH // 4) * 4
        if any(x0 <= bx < x1 and y0 <= by < y1 for x0, y0, x1, y1 in skip):
            continue
        if only and not any(x0 <= bx < x1 and y0 <= by < y1 for x0, y0, x1, y1 in only[0]):
            continue
        c0, c1, bits = struct.unpack_from("<HHI", data, off + 8)
        pal = palette(c0, c1)
        px = pal[[bits >> (2 * i) & 3 for i in range(16)]]
        w = red_weight(px, rlow)
        if w.max() < 0.05:
            continue                                    # no green here: block stays byte-identical
        new = px + (to_red(px) - px) * w[:, None]
        n0, n1, nidx = encode(new)
        struct.pack_into("<HHI", out, off + 8, n0, n1, nidx)   # alpha bytes (off..off+7) untouched
        n += 1
    return bytes(out), n

def check(data, path):
    if data[:4] != b"DDS " or data[0x54:0x58] not in (b"DXT2", b"DXT3", b"DXT4", b"DXT5"):
        raise SystemExit(f"{path}: not a DXT2-5 DDS texture")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("game", help="folder containing game.exe and data/")
    ap.add_argument("--restore", action="store_true")
    ap.add_argument("--preview", metavar="PNG")
    a = ap.parse_args()
    common = os.path.join(a.game, "data", "Common")
    bak = os.path.join(common, "green_original")
    if not os.path.isdir(common):
        raise SystemExit(f"{common} not found")
    if a.restore:
        for f in FILES:
            src = os.path.join(bak, f)
            if os.path.exists(src):
                shutil.copyfile(src, os.path.join(common, f)); print("restored", f)
        return
    if a.preview:
        import io
        from PIL import Image
        def img(d):
            d = bytearray(d)
            if d[0x54:0x58] == b"DXT2": d[0x54:0x58] = b"DXT3"
            if d[0x54:0x58] == b"DXT4": d[0x54:0x58] = b"DXT5"
            im = Image.open(io.BytesIO(bytes(d))).convert("RGBA")
            bg = Image.new("RGBA", im.size, (30, 30, 60, 255)); bg.alpha_composite(im)
            return bg.convert("RGB")
        sheet = Image.new("RGB", (512 * len(FILES), 512 * 2))
        for i, f in enumerate(FILES):
            src = os.path.join(bak, f)
            data = open(src if os.path.exists(src) else os.path.join(common, f), "rb").read()
            check(data, f)
            sheet.paste(img(data).resize((512, 512)), (512 * i, 0))
            sheet.paste(img(recolour(data, f)[0]).resize((512, 512)), (512 * i, 512))
        sheet.save(a.preview); print("wrote", a.preview); return
    os.makedirs(bak, exist_ok=True)
    for f in FILES:
        path = os.path.join(common, f)
        orig = os.path.join(bak, f)
        if not os.path.exists(orig):
            shutil.copyfile(path, orig)            # always recolour from the pristine original
        data = open(orig, "rb").read()
        check(data, f)
        new, n = recolour(data, f)
        open(path, "wb").write(new)
        print(f"recoloured {f} ({n} blocks)")

if __name__ == "__main__":
    main()

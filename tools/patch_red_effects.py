#!/usr/bin/env python3
"""Turn HOMURA's green kill effects red, by patching game.exe itself.

Three changes, all in the game's code (no shim, no per-frame work in the shim):

1. Kill-glow blobs: the game sets their colour as plain float immediates
   (0.5, 1.0, 0.25 = bright green). 18 of them become red (1.0, 0.2, 0.1).
2. Kill clouds / mist: every sprite colour is packed by one routine at 0x4115F0.
   A 115-byte check is added in the unused tail of the .text section and called
   from the start of that routine. If the colour is exactly one of the two green
   mist tints, (0, 0.5, 0) or (0.1, 1.0, 0.1), it swaps red and green, giving a
   dark red / bright red. Every other colour passes through untouched, so the dark
   smoke (0, 0.1, 0), the player's aura and the bullets stay as they were.
3. Boss / big mist: the mist is a particle system drawn on a grid of colour cells. The
   colours of its particles and the colour the grid starts from (0, 0.5, 0) are float
   constants in the code; 36 of them have red and green swapped. The boss's poison gas
   is a different effect and stays green.

    python tools/patch_red_effects.py roms/Homura            # patch (backs up to game.exe.orig)
    python tools/patch_red_effects.py roms/Homura --restore  # put the original back

Every edit checks the original bytes first, so it only applies to the exact
original game.exe and refuses anything else.
"""
import os, shutil, struct, sys

ORIGINAL_SIZE = 1433600

# (file offset, original float bits, new float bits): green kill-glow -> red
DWORD_PATCHES = [
    (0x552F8, 0x3F000000, 0x3F800000),
    (0x55300, 0x3F800000, 0x3E4CCCCD),
    (0x55308, 0x3E800000, 0x3DCCCCCD),
    (0x55318, 0x3F000000, 0x3F800000),
    (0x55320, 0x3F800000, 0x3E4CCCCD),
    (0x55328, 0x3E800000, 0x3DCCCCCD),
    (0x559E0, 0x3F000000, 0x3F800000),
    (0x559EB, 0x3F800000, 0x3E4CCCCD),
    (0x559F6, 0x3E800000, 0x3DCCCCCD),
    (0x55A09, 0x3F000000, 0x3F800000),
    (0x55A11, 0x3F800000, 0x3E4CCCCD),
    (0x55A1C, 0x3E800000, 0x3DCCCCCD),
    (0x55DC9, 0x3F000000, 0x3F800000),
    (0x55DD4, 0x3F800000, 0x3E4CCCCD),
    (0x55DDF, 0x3E800000, 0x3DCCCCCD),
    (0x55DF2, 0x3F000000, 0x3F800000),
    (0x55DFA, 0x3F800000, 0x3E4CCCCD),
    (0x55E05, 0x3E800000, 0x3DCCCCCD),
    # boss / big mist: the particle colours and the mist grid's starting colour, red and green swapped
    (0x32BFA, 0x00000000, 0x3F000000),
    (0x32C04, 0x3F000000, 0x00000000),
    (0x32C22, 0x00000000, 0x3F000000),
    (0x32C2C, 0x3F000000, 0x00000000),
    (0x32C4F, 0x00000000, 0x3E800000),
    (0x32C59, 0x3E800000, 0x00000000),
    (0x32C77, 0x00000000, 0x3E800000),
    (0x32C81, 0x3E800000, 0x00000000),
    (0x32CA9, 0x00000000, 0x3E99999A),
    (0x32CB3, 0x3E99999A, 0x00000000),
    (0x32CD1, 0x00000000, 0x3E99999A),
    (0x32CDB, 0x3E99999A, 0x00000000),
    (0x32CFE, 0x00000000, 0x3E19999A),
    (0x32D08, 0x3E19999A, 0x00000000),
    (0x32D26, 0x00000000, 0x3E19999A),
    (0x32D30, 0x3E19999A, 0x00000000),
    (0x32E08, 0x0056281C, 0x00562818),
    (0x32E0E, 0x0056280C, 0x00562808),
    (0x32EEB, 0x00000000, 0x3F4CCCCD),
    (0x32EF5, 0x3F4CCCCD, 0x00000000),
    (0x32F13, 0x00000000, 0x3F4CCCCD),
    (0x32F1D, 0x3F4CCCCD, 0x00000000),
    (0x32F40, 0x00000000, 0x3F4CCCCD),
    (0x32F4A, 0x3F4CCCCD, 0x00000000),
    (0x32F68, 0x00000000, 0x3F4CCCCD),
    (0x32F72, 0x3F4CCCCD, 0x00000000),
    (0x3300A, 0x00562874, 0x00562870),
    (0x33014, 0x00562864, 0x00562860),
    (0x33076, 0x00562874, 0x00562870),
    (0x3307C, 0x00562864, 0x00562860),
    (0x487DB, 0x00000000, 0x3F000000),
    (0x487E3, 0x3F000000, 0x00000000),
    (0x51A48, 0x00000000, 0x3F000000),
    (0x51A53, 0x3F000000, 0x00000000),
    (0x53F87, 0x00000000, 0x3F000000),
    (0x53F92, 0x3F000000, 0x00000000),
]

# (file offset, original bytes, new bytes)
BYTE_PATCHES = [
    # entry of the colour-pack routine 0x4115F0: "sub esp,14h / push ebx / push esi"
    # becomes "jmp 0x531D10"
    (0x115F0, bytes.fromhex("83ec145356"), bytes.fromhex("e91b071200")),
    # the colour check itself, in the zero-filled tail of .text (VA 0x531D10)
    (0x131D10, bytes(115), bytes.fromhex(
    "8b4424048b500481fa48e1fa3e721b81fa5c8f023f771381380ad7233c774a81"
    "78080ad7233c7741eb3581faa4707d3f723781faae47813f772f8b1081faec51"
    "b83d722581faae47e13d771d8b500881faec51b83d721281faae47e13d770a8b"
    "10ff70048f0089500483ec145356e972f8edff"
    )),
]


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not args:
        sys.exit(__doc__)
    exe = os.path.join(args[0], "game.exe")
    bak = exe + ".orig"
    if "--restore" in sys.argv:
        if not os.path.exists(bak):
            sys.exit("no backup found: " + bak)
        shutil.copyfile(bak, exe)
        print("restored", exe)
        return
    data = bytearray(open(exe, "rb").read())
    if len(data) != ORIGINAL_SIZE:
        sys.exit("game.exe has an unexpected size; this patch is for the original release only")
    done = sum(1 for o, _, n in DWORD_PATCHES if struct.unpack_from("<I", data, o)[0] == n)
    done += sum(1 for o, _, n in BYTE_PATCHES if bytes(data[o:o + len(n)]) == n)
    total = len(DWORD_PATCHES) + len(BYTE_PATCHES)
    if done == total:
        print("already patched")
        return
    if done:
        sys.exit("game.exe is partly patched; run with --restore first")
    for o, old, _ in DWORD_PATCHES:
        if struct.unpack_from("<I", data, o)[0] != old:
            sys.exit("unexpected bytes at 0x%X; not the original game.exe, nothing changed" % o)
    for o, old, _ in BYTE_PATCHES:
        if bytes(data[o:o + len(old)]) != old:
            sys.exit("unexpected bytes at 0x%X; not the original game.exe, nothing changed" % o)
    if not os.path.exists(bak):
        shutil.copyfile(exe, bak)
    for o, _, n in DWORD_PATCHES:
        struct.pack_into("<I", data, o, n)
    for o, _, n in BYTE_PATCHES:
        data[o:o + len(n)] = n
    open(exe, "wb").write(data)
    print("patched %s (original saved as %s)" % (exe, bak))


if __name__ == "__main__":
    main()

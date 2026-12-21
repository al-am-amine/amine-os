#!/usr/bin/env python3
"""Generate an AMINE OS Android bootanimation.zip. Pure Python (zlib only).

No PIL / no fonts needed: a hand-coded 5x7 bitmap font renders the wordmark, so
this is fully reproducible with the stdlib. Output is a valid bootanimation.zip
(entries STORED, per Android's SurfaceFlinger requirement) with one looping
part. Install to /product/media/bootanimation.zip (that is where this device's
animation lives) or /system/media/bootanimation.zip.
"""
import os, sys, zlib, struct, io, zipfile, math

W, H, FPS, NF = 1080, 2280, 20, 40      # canvas, fps, frames in the loop
GOLD = (212, 175, 55)
ORANGE = (255, 120, 20)

FONT = {
 'A': ["01110","10001","10001","11111","10001","10001","10001"],
 'M': ["10001","11011","10101","10101","10001","10001","10001"],
 'I': ["11111","00100","00100","00100","00100","00100","11111"],
 'N': ["10001","11001","10101","10011","10001","10001","10001"],
 'E': ["11111","10000","10000","11110","10000","10000","11111"],
 'O': ["01110","10001","10001","10001","10001","10001","01110"],
 'S': ["01111","10000","10000","01110","00001","00001","11110"],
 ' ': ["00000"]*7,
}


def png(buf, w, h):
    """Encode an RGB bytearray (w*h*3) as a PNG."""
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        rows += buf[y*w*3:(y+1)*w*3]
    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) +
            chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b""))


def stamp(buf, text, x0, y0, s, color):
    """Draw text at block-scale s (pixels per font cell), into buf."""
    cx = x0
    for ch in text:
        g = FONT.get(ch, FONT[' '])
        for ry, row in enumerate(g):
            for rx, bit in enumerate(row):
                if bit == '1':
                    for dy in range(s):
                        yy = y0 + ry*s + dy
                        base = (yy*W + cx + rx*s) * 3
                        for dx in range(s):
                            o = base + dx*3
                            buf[o] = color[0]; buf[o+1] = color[1]; buf[o+2] = color[2]
        cx += 6*s  # 5 wide + 1 space


def frame(i):
    buf = bytearray(W*H*3)              # black
    t = i / NF
    pulse = 0.55 + 0.45*math.sin(2*math.pi*t)   # 0.1..1.0 brightness
    g = tuple(int(c*pulse) for c in GOLD)
    text = "AMINE OS"
    s = 20                              # block size -> wordmark ~ 8*6*20=960px wide
    tw = len(text)*6*s
    x0 = (W - tw)//2
    y0 = H//2 - 7*s//2 - 60
    stamp(buf, text, x0, y0, s, g)
    # sweeping underline bar
    bar_y = y0 + 7*s + 40
    sweep = int((W-200) * ((math.sin(2*math.pi*t) + 1)/2)) + 60
    ob = tuple(int(c) for c in ORANGE)
    for yy in range(bar_y, bar_y+6):
        for xx in range(max(100, sweep-140), min(W-100, sweep+140)):
            o = (yy*W + xx)*3
            buf[o] = ob[0]; buf[o+1] = ob[1]; buf[o+2] = ob[2]
    # tagline dots
    return png(buf, W, H)


def build(out):
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    z = zipfile.ZipFile(out, "w", zipfile.ZIP_STORED)
    desc = f"{W} {H} {FPS}\np 0 0 part0\n"
    z.writestr("desc.txt", desc)
    for i in range(NF):
        z.writestr(f"part0/{i:04d}.png", frame(i))
    z.close()
    print(f"built {out}  ({os.path.getsize(out):,} B, {NF} frames @ {FPS}fps, {W}x{H})")


if __name__ == "__main__":
    build(sys.argv[1] if len(sys.argv) > 1 else "build/out/bootanimation.zip")

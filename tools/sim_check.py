#!/usr/bin/env python3
"""Assert a sim screenshot shows the dashboard, not a blank/black window.

Colors come from src/ui/dashboard.cpp: screen bg 0x0b0e14, card bg 0x151a23,
5-hour indicator 0x38bdf8, weekly 0xa78bfa, balance green 0x22c55e.
The dashboard has no entry animation, so samples are deterministic per
scenario; tol absorbs RGB565 quantization (<=8 per channel) and font AA.

Usage: sim_check.py shot.bmp [--degraded]
"""
import struct
import sys


def read_bmp24(path):
    data = open(path, "rb").read()
    assert data[:2] == b"BM", "not a BMP"
    off, = struct.unpack_from("<I", data, 10)
    w, = struct.unpack_from("<i", data, 18)
    h, = struct.unpack_from("<i", data, 22)          # negative = top-down
    bpp, = struct.unpack_from("<H", data, 28)
    assert bpp == 24 and h < 0, f"unexpected format bpp={bpp} h={h}"
    h = -h
    stride = (w * 3 + 3) // 4 * 4
    rows = []
    for y in range(h):
        base = off + y * stride
        px = data[base: base + w * 3]
        rows.append(bytes(b for i in range(0, len(px), 3)
                          for b in reversed(px[i:i + 3])))  # BGR -> RGB
    return w, h, b"".join(rows)


def px(w, img, x, y):
    i = (y * w + x) * 3
    return tuple(img[i:i + 3])


def near(a, b, tol=30):
    return all(abs(u - v) <= tol for u, v in zip(a, b))


def count_near(w, img, x0, x1, y0, y1, want, tol):
    return sum(1 for x in range(x0, x1) for y in range(y0, y1)
               if near(px(w, img, x, y), want, tol))


def main():
    path = sys.argv[1]
    degraded = "--degraded" in sys.argv
    w, h, img = read_bmp24(path)
    assert (w, h) == (320, 240), f"size {w}x{h}"

    # card interiors away from arcs/text must be card color, not black:
    for name, x, y in [("L card", 20, 40), ("R card", 300, 40)]:
        got = px(w, img, x, y)
        assert near(got, (0x15, 0x1a, 0x23)), f"{name} bg wrong: {got}"
    got = px(w, img, 2, 2)
    assert near(got, (0x0b, 0x0e, 0x14)), f"screen bg wrong: {got}"

    # arcs: left card x 6..156 y 28..178; indicator rings inside y 60..172.
    # (LVGL draws a small round-capped stub even at value 0, hence the
    # non-zero cyan floor in degraded; the balance label is created green and
    # the firmware keeps that color even for "n/a" — known cosmetic quirk, so
    # green is only asserted as a liveness check, not as a value signal.)
    cyan = count_near(w, img, 12, 150, 60, 172, (0x38, 0xbd, 0xf8), 70)
    violet = count_near(w, img, 170, 308, 60, 172, (0xa7, 0x8b, 0xfa), 70)
    green = count_near(w, img, 8, 150, 205, 238, (0x22, 0xc5, 0x5e), 70)
    assert green > 20, f"balance text missing (green={green})"
    if degraded:
        assert violet < 100, f"degraded weekly arc should be empty (violet={violet})"
        assert cyan < 500, f"degraded 5h arc should be ~empty (cyan={cyan})"
    else:
        assert cyan > 700, f"left arc too small (cyan={cyan})"
        assert violet > 700, f"weekly arc too small (violet={violet})"
    print(f"OK {w}x{h} cyan={cyan} violet={violet} green={green}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Assert a sim screenshot shows the dashboard, not a blank/black window.

Colors/geometry come from src/ui/dashboard.cpp: screen bg 0x0b0e14, row card
bg 0x151a23, border 0x232b38, filled segment 0x10b981 (emerald), unfilled
0x143226 (dim emerald), balance green 0x22c55e. Bars are custom-drawn (one
lv_obj per bar, 24 rects): rows 296x60 at y = 20/82/144 (1px border + 4px
pad), segments 10x16 at x = 17 + 12k, bar top = row y + 23.
The dashboard has no entry animation, so samples are deterministic per
scenario; tol absorbs RGB565 quantization (<=8 per channel) and font AA.

Usage: sim_check.py shot.bmp [--degraded] [--info]
"""
import struct
import sys

ROWS = 3
SEGS = 24
ROW_Y = (20, 82, 144)   # mirrors kRowsY + i * (kRowH + kRowGap)
BAR_TOP_OFF = 23        # kBarY within the row box
BAR_H = 16              # kSegH
SEG_X0 = 17             # content left: row x (12) + border (1) + pad (4)
SEG_STEP = 12           # kSegW + kSegGap

CARD = (0x15, 0x1A, 0x23)
SCREEN = (0x0B, 0x0E, 0x14)
GREEN = (0x22, 0xC5, 0x5E)
EMERALD = (0x10, 0xB9, 0x81)   # kColFill
AMBER = (0xFB, 0xBF, 0x24)     # kColWarm
HOT = (0xEF, 0x44, 0x44)       # kColHot
DIM = (0x14, 0x32, 0x26)       # kColDim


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


def classify(c):
    """Nearest-palette match with a sanity distance cap. RGB565 round-trips
    move colors <=8/channel (AA edges a bit more); anything farther is '?'
    (which the caller treats as geometry drift)."""
    best, bestd = "?", None
    for name, ref in (("fill", EMERALD), ("fill", AMBER), ("fill", HOT),
                      ("dim", DIM), ("card", CARD), ("screen", SCREEN)):
        d = max(abs(int(u) - int(v)) for u, v in zip(c, ref))
        if bestd is None or d < bestd:
            best, bestd = name, d
    return best if bestd <= 40 else "?"


def row_segments(w, img, i):
    """Classify the 3 center columns of each 10px segment on the bar's
    vertical middle line; majority wins (edges antialias against gaps)."""
    y = ROW_Y[i] + BAR_TOP_OFF + BAR_H // 2
    out = []
    for k in range(SEGS):
        votes = [classify(px(w, img, SEG_X0 + k * 12 + dx, y))
                 for dx in (3, 4, 5)]
        for want in ("fill", "dim", "card"):
            if votes.count(want) >= 2:
                out.append(want)
                break
        else:
            out.append("?")
    return out


def main():
    path = sys.argv[1]
    degraded = "--degraded" in sys.argv
    info = "--info" in sys.argv
    w, h, img = read_bmp24(path)
    assert (w, h) == (320, 240), f"size {w}x{h}"

    # row card interiors away from text must be card color, not black:
    for name, x, y in [("row 0", 200, 30), ("row 2", 200, 196)]:
        got = px(w, img, x, y)
        assert near(got, CARD), f"{name} bg wrong: {got}"

    if not info:
        # Top 5 px sync-progress strip (kProgH): pinned at y=0..4 full width.
        # sim_main fake progress: ok=0.45 (144 px emerald), degraded=1.0
        # (320 px amber — status color follows cc::Status). Bar track is
        # transparent, so pixels past the fill must stay screen bg. This
        # replaces the old (2,2) screen-bg sample, which the strip overlays.
        want_col = AMBER if degraded else GREEN
        y = 2
        lit = sum(1 for x in range(320) if near(px(w, img, x, y), want_col, 12))
        exp = 320 if degraded else 144        # round(p * 320), p from sim_main
        assert abs(lit - exp) <= 2, f"progress strip fill {lit}px, expected ~{exp}"
        if not degraded:  # ok scenario: partial fill -> bg beyond the strip
            assert near(px(w, img, 310, y), SCREEN), "progress strip too wide"
        # exact 5 px height: row 3 (y=6..10) must stay screen bg
        for yy in (5, 6, 10):
            assert near(px(w, img, 160, yy), SCREEN), f"strip bleeds to y={yy}"
        print(f"progress strip: {lit}px at y={y}, height exact 5")

        # bars: every segment must classify as fill or dim (a '?' or 'card' in
        # the band means the geometry drifted from dashboard.cpp's constants).
        for i in range(ROWS):
            segs = row_segments(w, img, i)
            bad = [k for k, s in enumerate(segs) if s not in ("fill", "dim")]
            assert not bad, (f"row {i}: segments {bad} neither filled nor dim: "
                             + "".join({"fill": "F", "dim": "d", "card": "c",
                                        "?": "x"}[s] for s in segs))
            lit = sum(1 for s in segs if s == "fill")
            if degraded:
                # sim/sim_main.cpp degraded: fiveHour 61.5/50 = 123% -> the
                # >100% display guard: bar clamps to FULL (24 red segments),
                # label reads "100%+". Weekly + monthly absent (n/a) -> all-dim
                # bars (LVGL draws no round-cap stub unlike the old arcs).
                want = (SEGS, 0, 0)[i]
                assert lit == want, f"degraded row {i} fill={lit}, expected {want}"
            else:
                # sim/sim_main.cpp: 5h 21.5/50=43% -> 10, wk 120/200=60% -> 14,
                # monthly 36/(36+75.99)=32.1% -> 8 (half-up of pct*24/100)
                want = (10, 14, 8)[i]
                assert lit == want, f"row {i} fill count {lit}, expected {want}"
            print(f"row {i}: {lit}/{SEGS} segments")

        # the balance label is created green and the firmware keeps that color
        # even for "n/a" — known cosmetic quirk, so green is only a liveness
        # check, not a value signal.
        green = count_near(w, img, 8, 150, 205, 238, GREEN, 70)
        assert green > 20, f"balance text missing (green={green})"
        print(f"OK {w}x{h} green={green}")

    # "Refresh Now" pill (bg 0x233043, 120x30 at BOTTOM_RIGHT -8,-4 -> box
    # 192..312 x 206..236). It moved to the info page; tol 4 keeps the near-
    # neighbor card-border gray 0x232b38 (dG=5,dB=11) from false-positiving.
    pill = count_near(w, img, 192, 312, 208, 234, (0x23, 0x30, 0x43), 4)
    if info:
        assert pill > 400, f"refresh pill missing from info page (navy={pill})"
    else:
        assert pill < 20, f"refresh pill still on dashboard (navy={pill})"
    return 0


if __name__ == "__main__":
    sys.exit(main())

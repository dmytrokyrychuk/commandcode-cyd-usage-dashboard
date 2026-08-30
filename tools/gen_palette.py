#!/usr/bin/env python3
"""Generate docs/palette.html - the dashboard color one-pager.

Parses lv_color_hex(0x......) call sites straight out of src/ui/*.cpp so the
table can never drift from the firmware, then documents each color's RGB565
round-trip (what the ILI9341 actually receives).

Usage: python3 tools/gen_palette.py [-o docs/palette.html]
"""
import argparse
import datetime

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCES = ["src/ui/dashboard.cpp", "src/ui/display.cpp"]

# Any 6-digit hex literal: covers lv_color_hex(0x......) AND colors passed bare
# to helpers (mk_lbl(..., 0xe5e7eb)) or listed in arrays (colMap[] = {0x22c55e, ...}).
HEX_RE = re.compile(r"0x([0-9a-fA-F]{6})\b")

# role name, human note (keyed by lowercase hex)
ROLES = {
    "0b0e14": ("Screen background", "dashboard + boot screen canvas"),
    "151a23": ("Card background", "the 5-HOUR / WEEKLY / MONTHLY widget rows - intended dark navy"),
    "111827": ("Status bar background", "boot screen bottom bar"),
    "232b38": ("Border / track", "row border, boot arc track"),
    "233043": ("Button background", "Sync button (info page)"),
    "1f2937": ("Track / heartbeat-off", "boot arc track, dim heart dot"),
    "e5e7eb": ("Primary text", "values, title, button label"),
    "9ca3af": ("Muted text", "boot-screen demo clock"),
    "8b96a5": ("Row titles", "'5-HOUR LIMIT' / 'WEEKLY LIMIT' / 'MONTHLY LIMIT'"),
    "6b7280": ("Hint text", "reset countdowns, demo caption"),
    "38bdf8": ("Accent sky", "boot demo arc indicator, knob, demo %"),
    "22c55e": ("OK / balance", "green status, balance text, heartbeat, progress bar"),
    "fbbf24": ("Warning", "amber progress bar / >=70% bar fill, boot status text"),
    "ef4444": ("Critical", "red progress bar / >=90% bar fill, clamped '100%+' label"),
    "10b981": ("Bar fill", "emerald segment, usage < 70%"),
    "143226": ("Bar track", "unfilled segment = 15% emerald over card bg, flattened RGB565-exact"),
}


def rgb8(h):
    return (int(h, 16) >> 16 & 255, int(h, 16) >> 8 & 255, int(h, 16) & 255)


def to565(r, g, b):
    return (r >> 3, g >> 2, b >> 3)


def from565(q):
    return (round(q[0] * 255 / 31), round(q[1] * 255 / 63), round(q[2] * 255 / 31))


def clamp8(v):
    return max(0, min(255, v))


def panelify(h):
    """Illustrative approximation of what a cheap ILI9341 shows for hex `h`:
    RGB565 round-trip + a warm/magenta skew that grows as luminance drops
    (low-gray channels track high on these panels). NOT a measured transfer
    function - a teaching aid for the sim-vs-panel gap."""
    r, g, b = rgb8(h)
    lum = 0.2126 * r + 0.7152 * g + 0.0722 * b
    if lum < 40:
        dr, dg, db = 7, 1, 6
    elif lum < 100:
        dr, dg, db = 3, 1, 2
    else:
        dr, dg, db = 0, 0, 0
    q = from565(to565(clamp8(r + dr), clamp8(g + dg), clamp8(b + db)))
    return "%02x%02x%02x" % q




def build_mockup(title, caption, approx):
    """Recreation of ui::buildDashboard() at native 320x240, geometry copied
    from src/ui/dashboard.cpp (positions/sizes in comments)."""
    c = lambda h: panelify(h) if approx else h
    screen, card, border = c("0b0e14"), c("151a23"), c("232b38")
    text, muted, title_g, hint = c("e5e7eb"), c("9ca3af"), c("8b96a5"), c("6b7280")
    green = c("22c55e")
    fill, dim, warm, hot = c("10b981"), c("143226"), c("fbbf24"), c("ef4444")

    def row_svg(i, label, pct_txt, fill_n, reset_txt, colr):
        y = 20 + i * 62                      # kRowsY + i*(kRowH+kRowGap)
        segs = "".join(
            f'<rect x="{17 + k * 12}" y="{y + 23}" width="10" height="16" rx="2" '
            f'fill="#{colr if k < fill_n else dim}"/>'
            for k in range(24))
        return f"""
    <!-- row {i} at (12,{y}) 296x60 rx8 border 1 pad 4 -->
    <rect x="12" y="{y}" width="296" height="60" rx="8" fill="#{card}" stroke="#{border}" stroke-width="1"/>
    <text x="17" y="{y + 16}" font-size="11" letter-spacing="1" fill="#{title_g}">{label}</text>
    <text x="303" y="{y + 16}" font-size="11" text-anchor="end" fill="#{text}">{pct_txt}</text>
    {segs}
    <text x="17" y="{y + 50}" font-size="11" fill="#{hint}">{reset_txt}</text>"""

    return f"""
  <figure class="mock">
    <figcaption><b>{title}</b><span>{caption}</span></figcaption>
    <svg viewBox="0 0 320 240" width="640" height="480" role="img" aria-label="{title}"
         style="background:#{screen};image-rendering:auto" xmlns="http://www.w3.org/2000/svg">
    <!-- d_bar: 320x5 sync-progress strip pinned TOP_LEFT 0,0 (the header
         timer it replaced is gone); emerald indicator over a transparent
         track, mockup shows 45% of the refresh cycle elapsed -->
    <rect x="0" y="0" width="144" height="5" fill="#{green}"/>
{row_svg(0, "5-HOUR LIMIT", "43%", 10, "Resets in 42m", fill)}
{row_svg(1, "WEEKLY LIMIT", "60%", 14, "Resets in 3d 0h", fill)}
{row_svg(2, "MONTHLY LIMIT", "84%", 20, "Resets on Sep 1", warm)}
    <!-- d_bal: BOTTOM_LEFT 8,-4, montserrat_28 green -->
    <text x="8" y="229" font-size="24" font-weight="600" fill="#{green}">$18.42 left</text>
    <!-- fwdHint: BOTTOM_RIGHT -8,-8, montserrat_14 hint gray. The Sync pill
         moved to the info page (page 2 of the pager) - see build_info_mockup. -->
    <text x="312" y="229" text-anchor="end" font-size="12" fill="#{hint}">Info &#8594;</text>
    </svg>
  </figure>"""


def build_info_mockup(title, caption, approx):
    """Recreation of the info page (page 2 of buildDashboard()'s horizontal
    scroll-snap pager), geometry copied from src/ui/dashboard.cpp."""
    c = lambda h: panelify(h) if approx else h
    screen, card, border = c("0b0e14"), c("151a23"), c("232b38")
    text, title_g, hint = c("e5e7eb"), c("8b96a5"), c("6b7280")
    btnbg = c("233043")

    def card_svg(y, label, val, cap):
        cap_svg = (f'\n    <text x="17" y="{y + 54}" font-size="11" '
                   f'fill="#{hint}">{cap}</text>' if cap else "")
        return f"""
    <!-- make_info_card at (12,{y}) 296x60 rx8 border 1 pad 4 -->
    <rect x="12" y="{y}" width="296" height="60" rx="8" fill="#{card}" stroke="#{border}" stroke-width="1"/>
    <text x="17" y="{y + 16}" font-size="11" letter-spacing="1" fill="#{title_g}">{label}</text>
    <text x="17" y="{y + 38}" font-size="13" fill="#{text}">{val}</text>{cap_svg}"""

    return f"""
  <figure class="mock">
    <figcaption><b>{title}</b><span>{caption}</span></figcaption>
    <svg viewBox="0 0 320 240" width="640" height="480" role="img" aria-label="{title}"
         style="background:#{screen};image-rendering:auto" xmlns="http://www.w3.org/2000/svg">
    <!-- ih: TOP_LEFT 8,4, montserrat_14, letter-spacing 1 -->
    <text x="8" y="19" font-size="12" letter-spacing="1" fill="#{title_g}">NETWORK</text>
{card_svg(20, "WIFI SSID", "MyHome-5G", "")}
{card_svg(82, "IP ADDRESS", "192.168.4.1", "AP - provisioning")}
    <!-- i_btn: BOTTOM_RIGHT -8,-4, 120x30, bg 0x233043, rx 15 -->
    <rect x="192" y="206" width="120" height="30" rx="15" fill="#{btnbg}"/>
    <text x="252" y="224" text-anchor="middle" font-size="12" fill="#{text}">&#8635; Refresh Now</text>
    <!-- backHint: BOTTOM_LEFT 8,-8, montserrat_14 hint gray -->
    <text x="8" y="229" font-size="12" fill="#{hint}">&#8592; Usage</text>
    </svg>
  </figure>"""


def scan():
    """Return {hex: [(file, line), ...]} for every color literal (deduped)."""
    hits = {}
    for rel in SOURCES:
        for i, line in enumerate((ROOT / rel).read_text().splitlines(), 1):
            for m in HEX_RE.finditer(line):
                site = (rel, i)
                if site not in hits.setdefault(m.group(1).lower(), []):
                    hits[m.group(1).lower()].append(site)
    return hits


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--output", default="docs/palette.html")
    args = ap.parse_args()

    hits = scan()
    unknown = sorted(set(hits) - set(ROLES))
    if unknown:
        print(f"warning: colors without ROLES entries: {unknown}")

    today = datetime.date.today().isoformat()
    cards = []
    for h in sorted(hits, key=lambda k: (rgb8(k)[0] + rgb8(k)[1] + rgb8(k)[2])):
        r, g, b = rgb8(h)
        q = from565(to565(r, g, b))
        qhex = "%02x%02x%02x" % q
        drift = max(abs(q[0] - r), abs(q[1] - g), abs(q[2] - b))
        lum = 0.2126 * r + 0.7152 * g + 0.0722 * b
        txt = "#e5e7eb" if lum < 140 else "#0b0e14"
        name, note = ROLES.get(h, ("(uncatalogued)", "add a ROLES entry in tools/gen_palette.py"))
        where = ", ".join(f"{f.split('/')[-1]}:{ln}" for f, ln in hits[h])
        same = "identical" if q == (r, g, b) else f"max channel drift {drift}"
        cards.append(f"""      <div class="swatch" style="--bg:#{h};--txt:{txt}">
        <div class="chip">
          <span class="chip-hex">#{h.upper()}</span>
          <span class="chip-name">{name}</span>
        </div>
        <div class="meta">
          <div><b>RGB888</b> rgb({r}, {g}, {b})</div>
          <div><b>RGB565 round-trip</b> #{qhex.upper()} ({', '.join(map(str, q))}) &mdash; {same}</div>
          <div class="note">{note}</div>
          <div class="src">{where}</div>
        </div>
      </div>""")

    # demo bar pair for the card color at the centre of the complaint
    ch = "151a23"
    cr, cg, cb = rgb8(ch)
    cq = from565(to565(cr, cg, cb))
    cqhex = ("%02x%02x%02x" % cq).upper()

    html = f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>CYD Usage Dashboard - Palette Reference</title>
<style>
  :root {{ color-scheme: dark; }}
  * {{ box-sizing: border-box; }}
  body {{
    margin: 0; padding: 32px 24px 64px;
    background: #060810; color: #e5e7eb;
    font: 14px/1.55 "Segoe UI", system-ui, -apple-system, sans-serif;
  }}
  .wrap {{ max-width: 1060px; margin: 0 auto; }}
  h1 {{ font-size: 22px; margin: 0 0 4px; letter-spacing: .3px; }}
  .sub {{ color: #8b96a5; margin: 0 0 28px; }}
  .sub code {{ color: #9ca3af; }}
  h2 {{ font-size: 15px; text-transform: uppercase; letter-spacing: 1.2px;
       color: #9ca3af; margin: 36px 0 14px; border-bottom: 1px solid #232b38; padding-bottom: 6px; }}
  .mocks {{ display: grid; grid-template-columns: repeat(auto-fit, minmax(360px, 1fr)); gap: 18px; }}
  figure.mock {{ margin: 0; }}
  figure.mock figcaption {{ margin-bottom: 8px; }}
  figure.mock figcaption b {{ display: block; font-size: 13px; color: #e5e7eb; }}
  figure.mock figcaption span {{ font-size: 12px; color: #8b96a5; }}
  figure.mock svg {{ width: 100%; height: auto; border: 1px solid #232b38; border-radius: 8px;
                     box-shadow: 0 4px 18px rgba(0,0,0,.5); }}
  figure.mock text {{ font-family: "Segoe UI", system-ui, sans-serif; }}
  .mocknote {{ color: #6b7280; font-size: 12px; margin-top: 10px; }}
  .grid {{ display: grid; grid-template-columns: repeat(auto-fill, minmax(320px, 1fr)); gap: 14px; }}
  .swatch {{ border: 1px solid #232b38; border-radius: 10px; overflow: hidden; background: #0e121b; }}
  .chip {{
    background: var(--bg); color: var(--txt);
    padding: 14px 16px; display: flex; justify-content: space-between; align-items: baseline;
  }}
  .chip-hex {{ font: 700 17px/1 Consolas, "Cascadia Code", monospace; letter-spacing: .5px; }}
  .chip-name {{ font-size: 11px; opacity: .85; text-transform: uppercase; letter-spacing: 1px; }}
  .meta {{ padding: 10px 16px 12px; color: #b6bec9; font-size: 12.5px; display: grid; gap: 3px; }}
  .meta b {{ color: #8b96a5; font-weight: 600; }}
  .note {{ color: #e5e7eb; }}
  .src {{ color: #6b7280; font: 11px/1.4 Consolas, monospace; }}
  .panel {{
    background: #10141d; border: 1px solid #232b38; border-radius: 10px;
    padding: 16px 18px; margin-top: 8px; color: #c3cad4;
  }}
  .panel h3 {{ margin: 14px 0 8px; font-size: 14px; color: #e5e7eb; }}
  .panel h3:first-child {{ margin-top: 0; }}
  .panel p {{ margin: 0 0 10px; }}
  .panel code {{ font: 12px Consolas, monospace; color: #38bdf8; }}
  .bars {{ display: grid; gap: 2px; margin: 12px 0 6px; }}
  .bar {{ height: 28px; display: flex; align-items: center; padding: 0 10px;
         font: 11.5px Consolas, monospace; border-radius: 4px; border: 1px solid #232b38; }}
  .legend {{ color: #6b7280; font-size: 12px; margin-top: 4px; }}
  .flag {{ color: #fbbf24; font-weight: 600; }}
  ol {{ margin: 8px 0 0; padding-left: 22px; }}
  ol li {{ margin-bottom: 6px; }}
  footer {{ margin-top: 34px; color: #6b7280; font-size: 12px; }}
  footer code {{ color: #8b96a5; }}
</style>
</head>
<body>
<div class="wrap">
  <h1>CYD Usage Dashboard &mdash; Color Palette</h1>
  <p class="sub">Every color literal (<code>lv_color_hex()</code>, label helpers, status
  <code>colMap</code>) in <code>src/ui/dashboard.cpp</code> + <code>src/ui/display.cpp</code>
  (LVGL 8.3 &rarr; LovyanGFX &rarr; ILI9341, RGB565). {len(hits)} colors,
  scanned {today}.</p>

  <h2>Dashboard mockup</h2>
  <p class="mocknote">The screen is a two-page horizontal scroll-snap pager: page 0 is
  the usage dashboard below left, page 1 (swipe right, or tap the <b>Info &rarr;</b>
  hint) is the network page below right &mdash; the Sync pill lives there now.</p>
  <div class="mocks">
{build_mockup("Page 0: dashboard, as the sim renders it",
              "exact hex from dashboard.cpp on a gamma-neutral display", approx=False)}
{build_info_mockup("Page 1: network info, as the sim renders it",
                   "NETWORK header, SSID/IP cards, Sync pill", approx=False)}
{build_mockup("Approx. what the CYD panel shows (dashboard)",
              "same pixels + typical ILI9341 low-gray warm skew (illustrative, not measured)", approx=True)}
{build_info_mockup("Approx. what the CYD panel shows (info page)",
                   "same pixels + typical ILI9341 low-gray warm skew (illustrative, not measured)", approx=True)}
  </div>
  <p class="mocknote">Recreation of <code>ui::buildDashboard()</code> at native 320&times;240
  (2&times; zoom): geometry and colors copied from <code>src/ui/dashboard.cpp</code> &mdash;
  three 296&times;60 rows at y=20/82/144, each a 24-segment bar of 10&times;16 px tiles with
  2&nbsp;px gaps (24&times;10&nbsp;+&nbsp;23&times;2&nbsp;=&nbsp;286&nbsp;px, verified against
  real <code>ccyd_sim</code> BMP captures), sample values 43&nbsp;% / 60&nbsp;% / 84&nbsp;%
  (last one amber, the &ge;70&nbsp;% threshold). <b>Status update (photo of this exact page vs.
  the real CYD):</b> the panel&rsquo;s actual defect at the time was stronger than this warm-skew
  model &mdash; gray arcs rendered <span style="color:#86efac"><b>bright green</b></span>, the navy
  Sync button <span style="color:#fca5a5"><b>red</b></span>, and card bg a hard pink. Those are
  not gamma artifacts: they are the RGB565 <b>byteswap</b> fingerprint (0x232b38&rarr;(66,231,8)
  green, 0x233043&rarr;(140,4,8) red, 0x151a23&rarr;(197,130,132) pink &mdash; every channel
  matches the photo). Fixed at the flush site (<code>pushPixels(..., true)</code>); the low-gray
  warm cast modeled on the right is a real but minor panel effect, kept here as the expected
  residual difference between sim and hardware.</p>

  <h2>Swatches</h2>
  <div class="grid">
{chr(10).join(cards)}
  </div>

  <h2>Why the sim and the physical panel disagree</h2>
  <div class="panel">
    <h3>1. What this comparison is for</h3>
    <p>The left mockup is what the sim (and after the byteswap fix, the firmware's intent)
    renders. The right one models the <i>residual</i> hardware effect that remains even with
    correct pixel data: the dark ramp (<code>#0b0e14</code>&ndash;<code>#233043</code>) sits at
    gray level 1&ndash;8 of 31 in RGB565, the bottom of the ILI9341 gamma curve, where cheap
    panels track low-grays slightly warm. That cast is real but mild — an order of magnitude
    subtler than the byteswap bug the photo actually caught (section 2). If a side-by-side
    still looks this warm after a correct flash, that is panel physics; if it looks
    <i>hue-rotated</i> (green grays, red navies), suspect data corruption again.</p>
    <div class="bars">
      <div class="bar" style="background:#{ch};color:#e5e7eb">intended&nbsp;&nbsp;#{ch.upper()}&nbsp;&nbsp;rgb({cr}, {cg}, {cb})</div>
      <div class="bar" style="background:#{cqhex.lower()};color:#e5e7eb">RGB565 round-trip&nbsp;&nbsp;#{cqhex}&nbsp;&nbsp;rgb({cq[0]}, {cq[1]}, {cq[2]})</div>
    </div>
    <p class="legend">Both bars are what the sim draws. The panel adds its own low-gray
    red/magenta skew on top &mdash; no amount of correct hex will remove that.</p>

    <h3>2. The real culprit (confirmed): RGB565 byteswap at the flush boundary</h3>
    <p>The hardware showed the byteswap fingerprint, not a gamma cast: gray arc track
    <code>#232b38</code> &rarr; <b>bright green</b> rgb(66,231,8), navy Sync button
    <code>#233043</code> &rarr; <b>red</b> rgb(140,4,8), card <code>#151a23</code> &rarr;
    <b>hard pink</b> rgb(197,130,132), white text &rarr; green. Only pure black/white are
    565-byteswap-invariant &mdash; the earlier &ldquo;grays looked fine&rdquo; read was the
    trap that hid this. ESP32 sends the little-endian buffer as-is; ILI9341 latches the high
    byte first. Fix: swap <i>at the flush</i>
    (<code>gfx.pushPixels(px, len, /*swap=*/true)</code> in <code>display.cpp</code>) and
    keep <code>LV_COLOR_16_SWAP 0</code>, since the PC sim shares <code>lv_conf.h</code>
    and reads the buffer natively &mdash; flipping both cancels; swapping globally breaks
    the sim.</p>

    <h3>3. Verification status</h3>
    <ol>
      <li><b>Done &mdash; photo triage:</b> sim screenshot vs panel photo compared widget by
          widget; every mismatch matched the computed byteswap prediction, not a gamma cast.</li>
      <li><b>Done &mdash; fix flashed:</b> <code>pushPixels(..., true)</code> built green and
          uploaded over /dev/ttyUSB0. Confirm on hardware: grays return to gray, Sync pill is
          navy again, card bg reads blue-gray (possibly with the mild warm residual modeled on
          the right mockup above).</li>
      <li><b>Still open (optional):</b> if the residual warm cast bothers you, raise the dark
          ramp &mdash; <code>#151a23 &rarr; #1e293b</code>, <code>#0b0e14 &rarr; #111827</code>
          &mdash; and bump <code>tools/sim_check.py</code>&rsquo;s card assertions to match.</li>
    </ol>
  </div>

  <footer>Regenerate with <code>python3 tools/gen_palette.py</code> &mdash; call sites are
  parsed from source, so new colors appear automatically (add a ROLES entry for a proper
  name).</footer>
</div>
</body>
</html>
"""
    out = ROOT / args.output
    out.parent.mkdir(exist_ok=True)
    out.write_text(html)
    print(f"wrote {out} ({out.stat().st_size} bytes, {len(cards)} swatches)")


if __name__ == "__main__":
    main()

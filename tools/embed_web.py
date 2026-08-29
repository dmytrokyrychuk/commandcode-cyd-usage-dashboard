#!/usr/bin/env python3
"""Regenerate web/index_html.h (gzipped PROGMEM blob) from web/index.html."""
import gzip, pathlib

root = pathlib.Path(__file__).resolve().parent.parent
raw = (root / "web/index.html").read_bytes()
gz = gzip.compress(raw, 9)
out = [
    "/* GENERATED from web/index.html by tools/embed_web.py — do not edit. */",
    "#pragma once",
    "#include <Arduino.h>",
    f"// raw {len(raw)} B, gzipped {len(gz)} B",
    "static const uint8_t INDEX_HTML_GZ[] PROGMEM = {",
]
out += ["  " + ",".join(str(b) for b in gz[i : i + 24]) + "," for i in range(0, len(gz), 24)]
out += ["};", f"static const size_t INDEX_HTML_GZ_LEN = {len(gz)};"]
(root / "web/index_html.h").write_text("\n".join(out) + "\n")
print(f"embedded {len(raw)} B -> {len(gz)} B gz")

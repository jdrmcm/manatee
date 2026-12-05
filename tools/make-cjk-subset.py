#!/usr/bin/env python3
"""Cuts the bundled CJK fallback font from Noto Sans CJK JP Regular.

Keeps the characters of JIS X 0208, GB 2312, KS X 1001 and Big5 level 1,
kana, hangul jamo, CJK punctuation and full-width forms: about 14,000
characters, enough for titles in Japanese, Chinese and Korean.

usage: tools/make-cjk-subset.py [NotoSansCJK-Regular.ttc]
Needs fontTools (pyftsubset).
"""
import subprocess
import sys
import tempfile

src = sys.argv[1] if len(sys.argv) > 1 else "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc"
chars = set()


def dbcs(enc, leads, trails):
    for a in leads:
        for b in trails:
            try:
                chars.update(bytes([a, b]).decode(enc))
            except UnicodeDecodeError:
                pass


full = range(0xA1, 0xFF)
dbcs("euc_jp", full, full)
dbcs("gb2312", full, full)
dbcs("euc_kr", full, full)
dbcs("big5", range(0xA4, 0xC7), list(range(0x40, 0x7F)) + list(range(0xA1, 0xFF)))
for lo, hi in [(0x3000, 0x303F), (0x3040, 0x309F), (0x30A0, 0x30FF), (0x3130, 0x318F),
               (0x31F0, 0x31FF), (0x3200, 0x32FF), (0xFF00, 0xFFEF)]:
    chars.update(chr(c) for c in range(lo, hi + 1))
chars = sorted(c for c in chars if ord(c) > 0x2E7F)

with tempfile.NamedTemporaryFile("w", suffix=".txt", encoding="utf-8") as f:
    f.write("".join(chars))
    f.flush()
    subprocess.run(["pyftsubset", src, "--font-number=0", "--text-file=" + f.name,
                    "--output-file=assets/fonts/NotoSansCJKjp-Subset.otf",
                    "--layout-features=kern,vert,liga", "--no-hinting"], check=True)
print(len(chars), "characters")

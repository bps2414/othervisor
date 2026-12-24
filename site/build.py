#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The page of the project on the web, one per language, from page.html and the texts site.* of locales/.

    python3 site/build.py [OUTPUT]     writes dist/site: open its index.html, or publish the folder

.github/workflows/pages.yml publishes it. No dependencies, and the page asks nothing of other servers.
"""

import html
import json
import random
import re
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "brand"))
from brand import COLORS, DAY, DUSK, ROOT, SUN, VISOR, WATER, css, languages, logo  # noqa: E402

ADDRESS = "https://bps2414.github.io/othervisor/"
CODE = "https://github.com/bps2414/othervisor"
# Guides with a Portuguese copy; the other languages read the English one.
GUIDES = {"install": "docs/INSTALL", "games": "docs/GAMES", "headsets": "docs/HEADSETS", "help": "docs/TROUBLESHOOTING",
          "changes": "CHANGELOG", "security": "SECURITY"}


def gradient(colors):
    return ", ".join(f"{color} {at * 100:g}%" for at, color in colors)


def stars(count, seed):
    chance = random.Random(seed)
    return "".join(f'<circle cx="{chance.uniform(0, 1600):.0f}" cy="{chance.uniform(0, 1) ** 1.4 * 420:.0f}" r="{chance.uniform(0.6, 1.7):.1f}" '
                   f'opacity="{chance.uniform(0.35, 0.95):.2f}"/>' for _ in range(count))


def front(inset):
    """The outline of the visor of the logo, this much inside its edge."""
    left, top, right, bottom, corner, gap = 9 + inset, 19 + inset, 55 - inset, 45 - inset, 9 - inset, 12.5 + inset
    reach = (gap ** 2 - (49.124 - bottom) ** 2) ** 0.5
    arc = f"a{corner:.3f} {corner:.3f} 0 0 1"
    return (f"M{left + corner:.3f} {top:.3f}H{right - corner:.3f}{arc} {corner:.3f} {corner:.3f}V{bottom - corner:.3f}"
            f"{arc} {-corner:.3f} {corner:.3f}H{32 + reach:.3f}A{gap:.3f} {gap:.3f} 0 0 0 {32 - reach:.3f} {bottom:.3f}"
            f"H{left + corner:.3f}{arc} {-corner:.3f} {-corner:.3f}V{top + corner:.3f}{arc} {corner:.3f} {-corner:.3f}z")


def page(code, tables):
    texts = tables[code]
    home = "" if code == "en" else "../"
    current = ' aria-current="page"'
    local = ".pt-BR" if code == "pt-BR" else ""
    values = {key: html.escape(text).replace("PS VR2", "PS\u00a0VR2") for key, text in texts.items() if key.startswith(("site.", "level."))}
    values |= {f"guide.{name}": f"{CODE}/blob/main/{path}{local}.md" for name, path in GUIDES.items()}
    values["guide.adapt"] = values["guide.headsets"] + ("#outro-headset" if local else "#another-headset")
    values |= {
        "lang": code, "home": home, "address": ADDRESS + ("" if code == "en" else f"{code}/"), "root": ADDRESS, "code": CODE,
        "download": "https://github.com/bps2414/othervisor-releases/releases",
        "visor": VISOR, "logo": logo(' aria-hidden="true"'), "stars": stars(120, 5), "stars_low": stars(170, 8), "glass": front(2.1),
        "sun_top": f"#{SUN[0]:06x}", "sun_bottom": f"#{SUN[1]:06x}", "night": f"#{COLORS['night']:06x}",
        "alternates": "".join(f'<link rel="alternate" hreflang="{one}" href="{ADDRESS}{"" if one == "en" else one + "/"}">\n' for one in tables)
        + f'<link rel="alternate" hreflang="x-default" href="{ADDRESS}">',
        "languages": "".join(
            f'<a href="{home or "./"}{"" if one == "en" else one + "/"}" lang="{one}" hreflang="{one}" title="{html.escape(table["_name"])}"'
            f'{current if one == code else ""}>{one[:2].upper()}</a>' for one, table in tables.items()),
        "texts": json.dumps({key.removeprefix("site."): text for key, text in texts.items()
                             if key.startswith(("site.check.", "site.games.", "site.install.cop"))}, ensure_ascii=False).replace("<", "\\u003c"),
    }
    return re.sub(r"\{\{([\w.]+)\}\}", lambda found: values[found[1]], (HERE / "page.html").read_text(encoding="utf-8"))


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "dist/site"
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    tables = languages()
    for code in tables:
        folder = out if code == "en" else out / code
        folder.mkdir(exist_ok=True)
        (folder / "index.html").write_text(page(code, tables), encoding="utf-8", newline="\n")
    style = (HERE / "site.css").read_text(encoding="utf-8")
    colors = css() + f"--dusk: {gradient(DUSK)}; --day: {gradient(DAY)}; --water: {gradient(WATER)}; " \
                     f"--sun-top: #{SUN[0]:06x}; --sun-bottom: #{SUN[1]:06x};"
    (out / "site.css").write_text(style.replace("/*COLORS*/", colors), encoding="utf-8", newline="\n")
    script = (HERE / "site.js").read_text(encoding="utf-8")
    (out / "site.js").write_text(script.replace("DUSK_COLORS", json.dumps(DUSK)), encoding="utf-8", newline="\n")
    (out / "logo.svg").write_text(logo() + "\n", encoding="utf-8", newline="\n")
    for path in ("brand/Onest.woff2", "brand/Onest-OFL.txt", "brand/readme/waiting.webp", "brand/readme/settings.webp", "site/share.jpg"):
        shutil.copy(ROOT / path, out)
    print(f"{out}: {len(tables)} languages, {sum(one.stat().st_size for one in out.rglob('*') if one.is_file()) // 1024} KB")


if __name__ == "__main__":
    main()

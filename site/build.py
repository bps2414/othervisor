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
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "brand"))
from brand import COLORS, DAY, DUSK, ROOT, SUN, VISOR, WATER, css, languages, logo  # noqa: E402

ADDRESS = "https://bps2414.github.io/othervisor/"
CODE = "https://github.com/bps2414/othervisor"
DOWNLOAD = "https://github.com/bps2414/othervisor-releases/releases"
RELEASES_CODE = "https://github.com/bps2414/othervisor-releases"
# Guides with a Portuguese copy; the other languages read the English one.
GUIDES = {"install": "docs/INSTALL", "games": "docs/GAMES", "headsets": "docs/HEADSETS", "help": "docs/TROUBLESHOOTING",
          "changes": "CHANGELOG", "security": "SECURITY"}
OG_LOCALES = {"en": "en_US", "pt-BR": "pt_BR", "es": "es_ES"}
FAQ_KEYS = ("delay", "quest3", "remoteplay", "safe", "files", "internet")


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


def lastmod():
    """ISO date of the latest commit touching site sources, or empty string if git is unavailable."""
    try:
        out = subprocess.check_output(
            ["git", "log", "-1", "--format=%cs", "--", "site", "locales", "brand", "VERSION"],
            cwd=ROOT, stderr=subprocess.DEVNULL, text=True).strip()
        return out
    except (OSError, subprocess.SubprocessError):
        return ""


def structured_data(code, address, tables, version):
    """JSON-LD graph for search engines and AI crawlers: SoftwareApplication + visible FAQPage."""
    texts = tables[code]
    graph = [
        {
            "@type": "SoftwareApplication",
            "@id": f"{ADDRESS}#software",
            "name": "Othervisor",
            "alternateName": "AnyVR",
            "description": texts["site.description"],
            "url": address,
            "downloadUrl": DOWNLOAD,
            "codeRepository": CODE,
            "softwareVersion": version,
            "applicationCategory": "GameApplication",
            "operatingSystem": "PlayStation 5 (homebrew), Meta Quest OS",
            "license": "https://www.gnu.org/licenses/gpl-3.0.html",
            "isAccessibleForFree": True,
            "offers": {"@type": "Offer", "price": "0", "priceCurrency": "USD"},
            "image": f"{ADDRESS}share.jpg",
            "inLanguage": list(tables),
            "sameAs": [CODE, RELEASES_CODE],
        },
        {
            "@type": "FAQPage",
            "@id": f"{address}#faq",
            "inLanguage": code,
            "mainEntity": [
                {
                    "@type": "Question",
                    "name": texts[f"site.questions.{key}"],
                    "acceptedAnswer": {"@type": "Answer", "text": texts[f"site.questions.{key}_text"]},
                }
                for key in FAQ_KEYS
            ],
        },
    ]
    return json.dumps({"@context": "https://schema.org", "@graph": graph}, ensure_ascii=False).replace("<", "\\u003c")


def robots():
    return f"User-agent: *\nAllow: /\n\nSitemap: {ADDRESS}sitemap.xml\n"


def sitemap(tables, updated):
    urls = {one: ADDRESS + ("" if one == "en" else f"{one}/") for one in tables}
    links = "".join(f'    <xhtml:link rel="alternate" hreflang="{one}" href="{url}"/>\n' for one, url in urls.items())
    links += f'    <xhtml:link rel="alternate" hreflang="x-default" href="{ADDRESS}"/>\n'
    mod = f"    <lastmod>{updated}</lastmod>\n" if updated else ""
    entries = "".join(f"  <url>\n    <loc>{url}</loc>\n{mod}{links}  </url>\n" for url in urls.values())
    return ('<?xml version="1.0" encoding="UTF-8"?>\n'
            '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9"\n'
            '        xmlns:xhtml="http://www.w3.org/1999/xhtml">\n'
            f"{entries}</urlset>\n")


def llms_txt(version):
    return f"""# Othervisor

> Free, open-source (GPL-3.0-or-later) homebrew software that lets PlayStation VR2 (PS VR2 / PSVR2) games on a homebrew-enabled PS5 be played wirelessly on another VR headset (Meta Quest 2 first) over a local network, with no PS VR2 and no PC in between.

Current version: {version} (experimental pre-release). Formerly known as AnyVR before publication.

## What Othervisor does

- Replaces three PS VR2 system libraries in memory (`libSceHmd2`, `libSceVrTracker2`, `libSceVrSetupDialog`) via ShadowMount+ global fake libraries so PS5 VR games run as if a PS VR2 were connected.
- Encodes both eyes directly on the PS5 hardware encoder (H.264 or H.265, up to 2560x1440 at 60 fps by default, or up to 4K / 120 Hz) and streams them over UDP to a native OpenXR headset app (`Othervisor.apk`).
- Sends 6DoF head and hand tracking, buttons, sticks and haptics back to the game, mapping Quest Touch controllers to PS VR2 Sense controllers.
- Streams game audio to the TV, the headset or both.
- Outside VR, streams the PS5 screen to a virtual cinema screen in the headset and emulates a DualSense controller.
- Includes a local web settings page served by the PS5 and an in-headset panel, with three languages: English, Portuguese (Brazil) and Spanish.

## How it differs from similar tools

- Unlike PS Remote Play or Chiaki (which stream a flat 2D TV screen), Othervisor runs PS5 PS VR2 / PSVR2 games in real stereoscopic 6DoF VR with tracked hands and Sense controller emulation.
- Unlike PC VR streaming setups, no PC is needed while playing (a computer is only used once to install).
- Unlike tools that run PC VR or PS VR1 games on a PS VR2 headset (such as Ghost VR), Othervisor does the reverse: it runs PS5 PS VR2 games on a non-PS VR2 headset (starting with Meta Quest).

## Compatibility and status (experimental)

- Tested headset: Meta Quest 2. Meta Quest 3, 3S, Pro and the first Quest are declared in the OpenXR app but have not been tested yet. PC VR headsets are not supported yet, though the UDP protocol is open and documented.
- Tested PS5 firmware: 13.60 (homebrew-enabled, with ShadowMount+, Payload Manager, FTP server and ELF loader; Othervisor does not explain how to modify a console). Other firmwares have not been tested yet.
- Tested games:
  - Resident Evil Village (VR mode): full VR tutorial played (head, hands, shooting, 60 fps, headset audio); menu text is not very sharp; long sessions untested.
  - Horizon Call of the Mountain: opening played (1440p 8-bit, subtitles/notices layer supported, TV mirror supported); black screen for about 45 s while loading; long sessions untested.
  - Beat Saber: started a song (Unity texture-slice layout, 91-120 fps on early screens); barely tried; one simulated launch stayed black until restarted.
  - Other PS VR2 games: untested.

## Measured latency (preliminary, still being measured)

Measured on one PS5 and one Meta Quest 2 over 5 GHz Wi-Fi (describes that setup, not a promise; more setups and versions are still being measured):

- 2560x1440 @ 60 fps, 30 Mbit/s (Recommended): 64-72 ms game-to-display (Resident Evil Village: ~71 ms at 59 fps).
- 2560x1440 @ 120 Hz, 10-bit (Beat Saber first screen): ~61 ms, 103-119 fps.
- 3840x2160 (4K) @ 60 fps, 10-bit, 60 Mbit/s: 85-88 ms (75-79 ms in 8-bit with 32 MB extra memory).
- PS5 pipeline alone (wired to PC): 0.9 ms GPU NV12 conversion, 4.5-6 ms H.265 encoding at 1440p (9.6-10.1 ms at 4K), 22-23 ms total to PC (10-12 ms in Beat Saber at 120 Hz).
- The headset app reprojects each frame to the latest head pose (hiding most latency when looking around) and uses pose prediction plus display pacing, while hands and game events still carry the full end-to-end delay.

## Links

- Website (English): {ADDRESS}
- Website (Português do Brasil): {ADDRESS}pt-BR/
- Website (Español): {ADDRESS}es/
- Source code: {CODE}
- Downloads (official releases): {DOWNLOAD}
- Install guide: {CODE}/blob/main/docs/INSTALL.md
- Tested games: {CODE}/blob/main/docs/GAMES.md
- Headsets and firmware: {CODE}/blob/main/docs/HEADSETS.md
- Architecture and measurements: {CODE}/blob/main/docs/ARCHITECTURE.md
- UDP protocol specification: {CODE}/blob/main/docs/PROTOCOL.md
- Settings reference: {CODE}/blob/main/docs/SETTINGS.md
- Roadmap and known limits: {CODE}/blob/main/docs/ROADMAP.md
- Troubleshooting: {CODE}/blob/main/docs/TROUBLESHOOTING.md
- Report a test result: {CODE}/issues/new?template=report.md
"""


def page(code, tables, version):
    texts = tables[code]
    home = "" if code == "en" else "../"
    current = ' aria-current="page"'
    local = ".pt-BR" if code == "pt-BR" else ""
    address = ADDRESS + ("" if code == "en" else f"{code}/")
    values = {key: html.escape(text).replace("PS VR2", "PS\u00a0VR2") for key, text in texts.items() if key.startswith(("site.", "level."))}
    values |= {f"guide.{name}": f"{CODE}/blob/main/{path}{local}.md" for name, path in GUIDES.items()}
    values["guide.adapt"] = values["guide.headsets"] + ("#outro-headset" if local else "#another-headset")
    values |= {
        "lang": code, "home": home, "address": address, "root": ADDRESS, "code": CODE, "download": DOWNLOAD,
        "og_locale": OG_LOCALES.get(code, code.replace("-", "_")),
        "og_alternates": "".join(f'<meta property="og:locale:alternate" content="{OG_LOCALES.get(one, one.replace("-", "_"))}">\n'
                                 for one in tables if one != code),
        "ld_json": structured_data(code, address, tables, version),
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
    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    for code in tables:
        folder = out if code == "en" else out / code
        folder.mkdir(exist_ok=True)
        (folder / "index.html").write_text(page(code, tables, version), encoding="utf-8", newline="\n")
    (out / "robots.txt").write_text(robots(), encoding="utf-8", newline="\n")
    (out / "sitemap.xml").write_text(sitemap(tables, lastmod()), encoding="utf-8", newline="\n")
    (out / "llms.txt").write_text(llms_txt(version), encoding="utf-8", newline="\n")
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

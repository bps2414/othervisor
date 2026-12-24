# SPDX-License-Identifier: GPL-3.0-or-later
"""The drawings of the README: the sunset that becomes the logo, and how it works in each language.

    uv run --no-project --with fonttools python brand/readme_art.py

Writes brand/readme/*.svg. GitHub shows them as pictures: no scripts and no fonts of ours, so the letters go as
outlines and what moves is CSS. Drawn as it ends, for whoever asked for less movement.
"""

import random
from pathlib import Path

from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

from brand import COLORS, ROOT, SUN, VISOR, languages

OUT = ROOT / "brand/readme"
LANGUAGES = ("en", "pt-BR")  # those with a README
HEX = {name: f"#{value:06x}" for name, value in COLORS.items()}

# The sea of the waiting room (quest/src/lobby.cpp), from the top of the sky to the horizon.
DUSK = ((0, "#0b1a24"), (0.3, "#1b3342"), (0.55, "#4d4a5a"), (0.78, "#a5665e"), (0.93, "#df8560"), (1, "#f2a06c"))
DAY = ((0, "#2f5a6b"), (0.35, "#6f7f86"), (0.65, "#d79a78"), (0.88, "#ffb983"), (1, "#ffd3a0"))
WATER = ((0, "#a8644f"), (0.07, "#6b4c4c"), (0.3, "#2a3a44"), (1, "#0a1a21"))


class Letters:
    """Text as outlines of the font of the project."""

    def __init__(self, weight):
        self.font = instantiateVariableFont(TTFont(ROOT / "brand/Onest.ttf"), {"wght": weight})
        self.names, self.glyphs = self.font.getBestCmap(), self.font.getGlyphSet()
        self.unit, self.mark, self.used = self.font["head"].unitsPerEm, f"w{weight}-", set()

    def width(self, text, size):
        return sum(self.glyphs[self.names[ord(one)]].width for one in text) * size / self.unit

    def outlines(self, text, x, y, size):
        """One path per letter, with the baseline at y."""
        scale = size / self.unit
        for one in text:
            glyph = self.glyphs[self.names[ord(one)]]
            pen = SVGPathPen(self.glyphs, lambda value: f"{value:.1f}".removesuffix(".0"))
            glyph.draw(TransformPen(pen, (scale, 0, 0, -scale, x, y)))
            if pen.getCommands():
                yield pen.getCommands()
            x += glyph.width * scale

    def path(self, text, x, y, size, fill, middle=False):
        """The same from shapes() that go once in the file."""
        x -= self.width(text, size) / 2 if middle else 0
        out, at = [], 0
        for one in text:
            name = self.names[ord(one)]
            if one != " ":
                self.used.add(name)
                out.append(f'<use href="#{self.mark}{self.font.getGlyphID(name)}" x="{at}"/>')
            at += self.glyphs[name].width
        scale = size / self.unit
        return f'<g fill="{fill}" transform="translate({x:.1f} {y:.1f}) scale({scale:.4f} {-scale:.4f})">{"".join(out)}</g>'

    def shapes(self):
        out = []
        for name in sorted(self.used, key=self.font.getGlyphID):
            pen = SVGPathPen(self.glyphs, lambda value: f"{value:.0f}")
            self.glyphs[name].draw(pen)
            out.append(f'<path id="{self.mark}{self.font.getGlyphID(name)}" d="{pen.getCommands()}"/>')
        return "".join(out)


def stops(colors):
    return "".join(f'<stop offset="{at}" stop-color="{color}"/>' for at, color in colors)


def down(name, colors):
    return f'<linearGradient id="{name}" x1="0" y1="0" x2="0" y2="1">{stops(colors)}</linearGradient>'


def soft(name, color, middle):
    return (f'<radialGradient id="{name}"><stop stop-color="{color}" stop-opacity="{middle}"/>'
            f'<stop offset=".45" stop-color="{color}" stop-opacity="{middle * 0.36:.3f}"/>'
            f'<stop offset="1" stop-color="{color}" stop-opacity="0"/></radialGradient>')


def banner():
    wide, tall, horizon = 1280, 400, 276
    chance = random.Random(7)
    bold, size, scale, gap = Letters(700), 122, 4.4, 40
    word = "Othervisor"
    left = (wide - 46 * scale - gap - bold.width(word, size)) / 2
    sun_x, sun_y, sun_r = left + 23 * scale, horizon - 28, 7.5 * scale
    visor = f"translate({sun_x - 32 * scale:.1f} {sun_y - 48.5 * scale:.1f}) scale({scale})"

    stars = "".join(
        f'<circle cx="{chance.uniform(20, wide - 20):.0f}" cy="{chance.uniform(0, 1) ** 1.5 * 120 + 12:.0f}" '
        f'r="{chance.uniform(0.7, 1.7):.1f}"{one}/>'
        for one in [""] * 26 + [f' class="k" style="animation-delay:-{i * 0.7:.1f}s"' for i in range(14)])

    def cloud(x, y, length, light):
        """A few long thin wisps, one over the other."""
        return "".join(
            f'<ellipse cx="{x + chance.uniform(-0.35, 0.35) * length:.0f}" cy="{y + chance.uniform(-7, 7):.0f}" '
            f'rx="{length * chance.uniform(0.3, 0.62):.0f}" ry="{chance.uniform(3, 7):.1f}" fill="url(#{light})"/>' for _ in range(6))

    clouds = (f'<g class="c1">{cloud(150, 128, 230, "warm")}{cloud(1080, 96, 300, "cool")}{cloud(690, 70, 240, "cool")}</g>'
              f'<g class="c2">{cloud(960, 232, 330, "warm")}{cloud(560, 246, 260, "warm")}{cloud(90, 214, 200, "warm")}</g>')

    # The path of the sun on the water: glints wider and rarer the closer they get.
    glints, y = [], horizon + 5.0
    while y < tall:
        away = (y - horizon) / (tall - horizon)
        half = sun_r * (0.95 + 1.25 * away) * chance.uniform(0.6, 1.05)
        thick = 1.6 + 4.2 * away
        aside = chance.uniform(-1, 1) * (4 + 16 * away)
        glints.append(f'<rect class="g" style="animation-duration:{chance.uniform(2.4, 4.6):.1f}s;animation-delay:-{chance.uniform(0, 4):.1f}s" '
                      f'x="{sun_x + aside - half:.1f}" y="{y:.1f}" width="{2 * half:.1f}" height="{thick:.1f}" rx="{thick / 2:.1f}" '
                      f'opacity="{0.95 - 0.68 * away:.2f}"/>')
        y += thick + 2.6 + 5 * away

    # Crests over the whole width. Each row repeats, so sliding one period closes the loop.
    rows = []
    for row in range(8):
        away = (row + 0.6) / 8
        level, period = horizon + 5 + (tall - horizon) * away ** 1.35, (320, 426, 640)[row % 3]
        marks = [(chance.uniform(0, period), chance.uniform(-3, 3), chance.uniform(16, 92) * (0.7 + away)) for _ in range(5)]
        d = "".join(f"M{at + turn * period:.0f} {level + lift:.1f}q{length / 2:.0f} {-1.5 - 2.5 * away:.1f} {length:.0f} 0"
                    for turn in range(-1, wide // period + 1) for at, lift, length in marks)
        rows.append(f'<path class="w" d="{d}" stroke="{("#ffc79c", "#7fa3ad")[row % 2]}" stroke-width="{1 + 1.4 * away:.1f}" '
                    f'opacity="{0.27 - 0.13 * away:.2f}" style="--p:{period}px;animation-duration:{26 - 13 * away:.0f}s'
                    f'{";animation-direction:reverse" if row % 3 == 1 else ""}"/>')

    letters = "".join(f'<path class="l" style="animation-delay:{3.1 + 0.06 * i:.2f}s" d="{d}"/>'
                      for i, d in enumerate(bold.outlines(word, left + 46 * scale + gap, sun_y - 28, size)))

    return f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {wide} {tall}" role="img" aria-label="Othervisor">
<title>Othervisor</title>
<style>
.w{{fill:none;stroke-linecap:round;animation:slide linear infinite}}
.g{{transform-box:fill-box;transform-origin:center;animation:shine ease-in-out infinite alternate}}
.k{{animation:blink 5s ease-in-out infinite alternate}}
.c1{{animation:drift 46s ease-in-out infinite alternate}}
.c2{{animation:drift 32s ease-in-out infinite alternate-reverse}}
.day{{opacity:0;animation:leave 4.2s ease-in both}}
.stars{{animation:come 3s 2.6s ease-out both}}
.sun{{animation:set 4s cubic-bezier(.22,.7,.3,1) both}}
.path{{animation:come 3s .8s ease-out both}}
.visor{{animation:rise 1.5s 2.1s cubic-bezier(.2,.8,.3,1) both}}
.mirror{{animation:come 1.6s 2.6s ease-out both}}
.l{{animation:rise .9s cubic-bezier(.2,.8,.3,1) both}}
@keyframes slide{{to{{transform:translateX(var(--p))}}}}
@keyframes shine{{from{{transform:scaleX(.62)}}to{{transform:scaleX(1.12)}}}}
@keyframes blink{{from{{opacity:.15}}}}
@keyframes drift{{from{{transform:translateX(-26px)}}to{{transform:translateX(26px)}}}}
@keyframes leave{{from{{opacity:1}}}}
@keyframes come{{from{{opacity:0}}}}
@keyframes set{{from{{transform:translateY(-196px)}}}}
@keyframes rise{{from{{opacity:0;transform:translateY(16px)}}}}
@media(prefers-reduced-motion:reduce){{*{{animation:none!important}}}}
</style>
<defs>
{down("dusk", DUSK)}{down("day", DAY)}{down("water", WATER)}
{down("disc", ((0, f"#{SUN[0]:06x}"), (1, f"#{SUN[1]:06x}")))}
{down("fade", ((0, "#fff"), (1, "#000")))}
{soft("glow", "#ffbe8a", 0.72)}{soft("shine", "#ff9e6a", 0.5)}{soft("warm", "#ffa07a", 0.5)}{soft("cool", "#8b8792", 0.34)}
<clipPath id="card"><rect width="{wide}" height="{tall}" rx="22"/></clipPath>
<clipPath id="sky"><rect width="{wide}" height="{horizon}"/></clipPath>
<clipPath id="sea"><rect y="{horizon}" width="{wide}" height="{tall - horizon}"/></clipPath>
<mask id="sink"><rect y="{horizon}" width="{wide}" height="{tall - horizon}" fill="url(#fade)"/></mask>
</defs>
<g clip-path="url(#card)">
<g clip-path="url(#sky)">
<rect width="{wide}" height="{horizon}" fill="url(#dusk)"/>
<g class="stars" fill="#e2ecee" opacity=".8">{stars}</g>
<rect class="day" width="{wide}" height="{horizon}" fill="url(#day)"/>
<g class="sun"><circle cx="{sun_x:.1f}" cy="{sun_y}" r="250" fill="url(#glow)"/></g>
{clouds}
<g class="sun"><circle cx="{sun_x:.1f}" cy="{sun_y}" r="{sun_r:.1f}" fill="url(#disc)"/></g>
</g>
<g clip-path="url(#sea)">
<rect y="{horizon}" width="{wide}" height="{tall - horizon}" fill="url(#water)"/>
<ellipse class="path" cx="{sun_x:.1f}" cy="{horizon}" rx="430" ry="92" fill="url(#shine)"/>
{"".join(rows)}
<g mask="url(#sink)"><g class="mirror"><path transform="matrix(1 0 0 -1 0 {2 * horizon}) {visor}" d="{VISOR}" fill="{HEX["text"]}" opacity=".11"/></g></g>
<g class="path" fill="#ffc08c">{"".join(glints)}</g>
</g>
<g class="visor"><path transform="{visor}" d="{VISOR}" fill="{HEX["text"]}"/></g>
<g fill="{HEX["text"]}">{letters}</g>
</g>
</svg>
"""


def how_it_works(texts):
    """The PS5 and the headset, with what goes from one to the other."""
    wide, tall = 960, 470
    plain, bold = Letters(500), Letters(700)
    say = {key.removeprefix("readme."): text for key, text in texts.items() if key.startswith("readme.")}
    left, right = (28, 330), (662, 270)  # x and width of each side

    def fits(font, text, size, room):
        return min(size, size * room / font.width(text, size))

    def side(x, width, title):
        return (f'<rect x="{x}" y="28" width="{width}" height="414" rx="20" fill="{HEX["area"]}" stroke="{HEX["line"]}" stroke-width="1.5"/>'
                + bold.path(title, x + 24, 70, 25, HEX["text"]))

    def box(x, y, width, height, title, note, color):
        size, small = fits(bold, title, 20, width - 40), fits(plain, note, 16, width - 40)
        middle = y + height / 2
        return (f'<rect x="{x}" y="{y}" width="{width}" height="{height}" rx="12" fill="{HEX["field"]}"/>'
                f'<rect x="{x}" y="{y + 14}" width="4" height="{height - 28}" rx="2" fill="{color}"/>'
                + bold.path(title, x + 20, middle - 4, size, HEX["text"]) + plain.path(note, x + 20, middle + 19, small, HEX["soft"]))

    def lane(y, text, color, back=False, seconds=2.4):
        """A line with its name above and dots that run to where it goes."""
        start, end = left[0] + left[1] + 14, right[0] - 14
        tip = f"M{start + 9} {y - 7}l-9 7 9 7" if back else f"M{end - 9} {y - 7}l9 7-9 7"
        length = end - start
        dots = "".join(f'<circle class="d" cx="{end if back else start}" cy="{y}" r="5" fill="{color}" '
                       f'style="--to:{-length if back else length}px;--at:{(-1 if back else 1) * length * (i + 0.5) / 4:.0f}px;'
                       f'animation-duration:{seconds}s;animation-delay:-{seconds * i / 4:.2f}s"/>' for i in range(4))
        return (f'<path d="M{start} {y}H{end}" stroke="{color}" stroke-opacity=".35" stroke-width="2"/>'
                f'<path d="{tip}" fill="none" stroke="{color}" stroke-width="2.5" stroke-linecap="round" stroke-linejoin="round"/>{dots}'
                + plain.path(text, (start + end) / 2, y - 17, fits(plain, text, 18, length - 6), HEX["text"], middle=True))

    a, b = left[0] + 20, right[0] + 20
    wa, wb = left[1] - 40, right[1] - 40
    middle = (left[0] + left[1] + right[0]) / 2
    chain = "".join(f'<path d="M{a + wa / 2 - 6:.0f} {y}l6 6 6-6" fill="none" stroke="{HEX["faint"]}" stroke-width="2.5" '
                    'stroke-linecap="round" stroke-linejoin="round"/>' for y in (169, 257))
    accent, good, calm = HEX["accent"], HEX["good"], HEX["warn"]
    drawn = f"""<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {wide} {tall}" role="img" aria-label="{say["alt"]}">
<title>{say["alt"]}</title>
<style>
.d{{transform:translateX(var(--at));animation:run linear infinite}}
@keyframes run{{from{{transform:none;opacity:0}}12%,88%{{opacity:1}}to{{transform:translateX(var(--to));opacity:0}}}}
@media(prefers-reduced-motion:reduce){{.d{{animation:none}}}}
</style>
<rect width="{wide}" height="{tall}" rx="22" fill="{HEX["night"]}"/>
{side(*left, "PS5")}
{box(a, 90, wa, 72, say["game"], say["game_d"], accent)}
{box(a, 178, wa, 72, say["libraries"], say["libraries_d"], accent)}
{box(a, 266, wa, 72, "libOthervisorStream", say["stream_d"], accent)}
{box(a, 354, wa, 72, say["service"], say["service_d"], calm)}
{chain}
{side(*right, say["headset"])}
{box(b, 178, wb, 160, say["app"], say["app_d"], accent)}
{box(b, 354, wb, 72, say["screen"], say["screen_d"], calm)}
<g transform="translate({b + wb / 2 - 45:.0f} 74) scale(1.4)"><path d="{VISOR}" fill="{HEX["text"]}"/><circle cx="32" cy="48.5" r="7.5" fill="{accent}"/></g>
<g transform="translate({middle} 124)" fill="none" stroke="{HEX["soft"]}" stroke-width="3" stroke-linecap="round"><path d="M-20-14a28 28 0 0 1 40 0M-12-5a17 17 0 0 1 24 0"/><circle cy="5" r="2.500" fill="{HEX["soft"]}"/></g>
{plain.path("Wi-Fi", middle, 154, 18, HEX["soft"], middle=True)}
{lane(226, say["picture"], accent)}
{lane(308, say["hands"], good, back=True, seconds=1.7)}
{lane(390, say["mirror"], calm, seconds=3)}
</svg>
"""
    return drawn.replace("</style>", f"</style>\n<defs>{plain.shapes()}{bold.shapes()}</defs>")


if __name__ == "__main__":
    OUT.mkdir(exist_ok=True)
    drawings = {"banner.svg": banner()}
    tables = languages()
    for code in LANGUAGES:
        drawings[f"how-it-works{'' if code == 'en' else '.' + code}.svg"] = how_it_works(tables[code])
    for name, text in drawings.items():
        (OUT / name).write_text(text, encoding="utf-8", newline="\n")
        print(f"brand/readme/{name}: {len(text.encode()) // 1024} KB")

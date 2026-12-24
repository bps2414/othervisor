# SPDX-License-Identifier: GPL-3.0-or-later
"""Looks at pictures so that nobody has to: black, frozen, torn, or with one eye missing.

Works on small gray copies made by ffmpeg, and needs nothing else.
"""
from pathlib import Path

from .base import Problem, ffmpeg

WIDTH, HEIGHT = 160, 90
BLACK = 10      # mean brightness, of 255, below which there is nothing to see
STILL = 0.25    # mean change between two pictures below which it is the same one
MOVED = 4.0     # and above which a part of it certainly changed


def source(path):
    """The input of ffmpeg: what the PS5 sends is recorded with no times in it, and a rate has to be told."""
    return [*(["-framerate", "60"] if Path(path).suffix in (".h264", ".h265") else []), "-i", path]


def frames(path, fps=5, seconds=60):
    """The pictures of a video or photo, small and gray, as bytes."""
    size = WIDTH * HEIGHT
    rate = [] if Path(path).suffix in (".png", ".jpg") else ["-t", seconds, "-vf"]
    scale = f"scale={WIDTH}:{HEIGHT}:flags=area,format=gray"
    done = ffmpeg(*source(path), *(rate + [f"fps={fps},{scale}"] if rate else ["-vf", scale]), "-f", "rawvideo", "-")
    data = done.stdout
    if len(data) < size:
        raise Problem(f"{Path(path).name}: no picture in it. {done.stderr.decode(errors='replace')[-300:]}")
    return [data[at:at + size] for at in range(0, len(data) - size + 1, size)]


def mean(data):
    return sum(data) / len(data)


def halves(picture):
    """The mean brightness of the left and right halves."""
    left = sum(sum(picture[y * WIDTH:y * WIDTH + WIDTH // 2]) for y in range(HEIGHT))
    return left * 2 / len(picture), (sum(picture) - left) * 2 / len(picture)


def change(a, b):
    """How much each row changed, on average."""
    return [sum(abs(x - y) for x, y in zip(a[at:at + WIDTH], b[at:at + WIDTH])) / WIDTH for at in range(0, len(a), WIDTH)]


def tear(rows):
    """The row where a picture stops being the new one and is still the old: all of it moved on one side, and nothing
    on the other. None when it is not like that."""
    least = HEIGHT // 8
    for at in range(least, HEIGHT - least):
        above, below = rows[:at], rows[at:]
        for still, moved in ((above, below), (below, above)):
            if max(still) < STILL * 2 and min(moved) > MOVED:
                return at
    return None


def look(pictures, fps=5, eyes=False):
    """What is wrong in them: [{"kind", "at" (s), "seconds" or "row", "text"}]. eyes = both eyes side by side."""
    problems, black, still, one_eye, torn = [], [], [], [], []

    def runs(marks, least):
        """Stretches of consecutive marked pictures, at least so many seconds long."""
        start = None
        for i, mark in enumerate([*marks, False]):
            if mark and start is None:
                start = i
            elif not mark and start is not None:
                if (i - start) / fps >= least:
                    yield start / fps, (i - start) / fps
                start = None

    for i, picture in enumerate(pictures):
        dark = mean(picture) < BLACK
        black.append(dark)
        left, right = halves(picture)
        one_eye.append(eyes and not dark and min(left, right) < BLACK / 2 and max(left, right) > 2 * BLACK)
        if i:
            rows = change(pictures[i - 1], picture)
            still.append(sum(rows) / len(rows) < STILL and not dark)
            if (at := tear(rows)) is not None:
                torn.append((i / fps, at))
    least = 0 if len(pictures) == 1 else 1
    for at, seconds in runs(black, least):
        problems.append({"kind": "black", "at": at, "seconds": seconds, "text": f"black for {seconds:.0f} s from {at:.0f} s"})
    for at, seconds in runs(one_eye, least):
        problems.append({"kind": "one-eyed", "at": at, "seconds": seconds, "text": f"one eye missing for {seconds:.0f} s from {at:.0f} s"})
    for at, seconds in runs(still, 3):
        problems.append({"kind": "frozen", "at": at, "seconds": seconds, "text": f"the same picture for {seconds:.0f} s from {at:.0f} s"})
    if len({row for _, row in torn}) >= 3:  # a menu that moves only below is always cut at the same row
        problems.append({"kind": "torn", "at": torn[0][0], "row": torn[0][1], "text": f"torn {len(torn)} times, first at {torn[0][0]:.1f} s"})
    return problems


def check(path, eyes=False, fps=5, still_is_wrong=True):
    """The problems of a file, and the mean brightness of its pictures."""
    seen = frames(path, fps)
    found = [one for one in look(seen, fps, eyes) if still_is_wrong or one["kind"] != "frozen"]
    return {"pictures": len(seen), "brightness": round(sum(map(mean, seen)) / len(seen), 1), "problems": found}


def snapshot(video, target, at=None):
    """One picture of a video as a file, whole."""
    # -ss after the input: without times in the file there is nowhere to jump to
    done = ffmpeg(*source(video), *(["-ss", at] if at else []), "-frames:v", "1", target)
    return target if not done.returncode and Path(target).exists() else None

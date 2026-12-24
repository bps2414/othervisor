# SPDX-License-Identifier: GPL-3.0-or-later
"""Known faults, recognized in the logs. What each one means and what to try is in locales/*.json, under
bench.fault.NAME and bench.fault.NAME.try."""
import re
from functools import lru_cache
from pathlib import Path

from .base import ROOT  # noqa: F401  (puts brand/ and the others in the path)

# name: (pattern, serious = a round with it is not good, least times it has to be there)
FAULTS = {
    "encoder_gave_up": (r"encoder: failed too often", True, 1),
    "encoder_silent": (r"encoder: no output", True, 1),
    "encoder_refused": (r"encoder: input \d+ refused", False, 1),
    "encoder_weak": (r"encoder: resource \d+, .*granted=0", False, 3),
    "memory": (r"memory: \d+ KiB (refused|could not be mapped)", False, 1),
    "memory_kept": (r"the memory of the game was not released in time|did not stop cleanly", True, 1),
    "gpu_late": (r"the GPU has not finished picture", True, 1),
    "wrong_version": (r"not the version libSceHmd2 expects", True, 1),
    "stream_missing": (r"streaming off: libOthervisorStream did not load", True, 1),
    "game_unread": (r"hooks: (/app0/eboot\.bin did not open|the header of .* is too large)", True, 1),
    "network_loss": (r"net: ([1-9]\d{2,}) of \d+ packets lost", False, 3),
    "bitrate_down": (r"net: bitrate \d+ -> \d+", False, 6),
    "image_too_big": (r"video: a \d+x\d+ image does not fit|net: a picture of \d+ bytes does not fit", True, 1),
    "https": (r"https: (no TLS|no connection|the (public DNS servers|system) did not find)", False, 1),
    "headset_opengl": (r"opengl: did not open|panel: the drawing did not start", True, 1),
    "decoder_full": (r"video: frame \d+ did not get in", False, 3),
    "crash": (r"Fatal signal|FATAL EXCEPTION|signal \d+ \(SIG|# A user thread receives a fatal signal", True, 1),
}
COMPILED = {name: re.compile(pattern) for name, (pattern, *_) in FAULTS.items()}


@lru_cache
def texts(language="en"):
    import sys
    sys.path.insert(0, str(ROOT / "brand"))
    from brand import languages
    every = languages()
    return every["en"] | every.get(language, {})


def recognize(text, language="en"):
    """[{"id", "serious", "count", "line", "cause", "try"}] of one log."""
    found = []
    for name, (_, serious, least) in FAULTS.items():
        lines = [line for line in text.splitlines() if COMPILED[name].search(line)]
        if len(lines) >= least:
            words = texts(language)
            found.append({"id": name, "serious": serious, "count": len(lines), "line": lines[0].strip()[:300],
                          "cause": words[f"bench.fault.{name}"], "try": words[f"bench.fault.{name}.try"]})
    return found


def known(folder, language="en"):
    """The same for every log in a folder, each fault once."""
    found = {}
    for path in sorted(Path(folder).glob("*.log")):
        for one in recognize(path.read_text(encoding="utf-8", errors="replace"), language):
            found.setdefault(one["id"], one | {"log": path.name})
    return list(found.values())

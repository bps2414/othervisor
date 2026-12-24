# SPDX-License-Identifier: GPL-3.0-or-later
"""The numbers of every round, by game and version, and what changed between two of them."""
import json
import sqlite3
from contextlib import closing

from .base import LOGS

# name: (words, unit, whether more is better, least change that counts: of the value, and absolute)
METRICS = {
    "fps": ("pictures a second", "", True, 0.04, 1.5),
    "fps_low": ("its worst seconds", "", True, 0.10, 4),
    "delay_ms": ("delay", "ms", False, 0.08, 4),
    "decode_ms": ("decoding", "ms", False, 0.15, 1.5),
    "start_s": ("until the picture", "s", False, 0.20, 5),
    "lost_minute": ("pictures lost a minute", "", False, 0.30, 3),
    "dropped_minute": ("pictures dropped a minute", "", False, 0.30, 5),
    "kbits": ("bitrate", "kbit/s", True, 0.15, 3000),
    "heat_rise": ("warmer by", "°C", False, 0.30, 2),
    "battery_hour": ("battery an hour", "%", False, 0.25, 5),
}


def open_history():
    LOGS.mkdir(parents=True, exist_ok=True)
    base = sqlite3.connect(LOGS / "history.sqlite")
    base.execute("CREATE TABLE IF NOT EXISTS rounds (id INTEGER PRIMARY KEY, time INTEGER, game TEXT, name TEXT, version TEXT, "
                 "headset TEXT, seconds REAL, good INTEGER, facts TEXT)")
    return base


def add(result):
    with closing(open_history()) as base, base:
        cursor = base.execute("INSERT INTO rounds (time, game, name, version, headset, seconds, good, facts) VALUES (?,?,?,?,?,?,?,?)",
                              (result["time"], result["game"], result["name"], result["version"], result["headset"],
                               result["seconds"], result["good"], json.dumps(result)))
        return cursor.lastrowid


def read(game=None, version=None, headset=None, before=None, limit=50):
    """Rounds, the newest first."""
    where, values = ["1"], []
    for name, value, how in (("game", game, "="), ("version", version, "GLOB"), ("headset", headset, "="), ("id", before, "<")):
        if value is not None:
            where.append(f"{name} {how} ?")
            values.append(f"{value}*" if how == "GLOB" else value)
    with closing(open_history()) as base:
        rows = base.execute(f"SELECT id, facts FROM rounds WHERE {' AND '.join(where)} ORDER BY id DESC LIMIT ?",
                            (*values, limit)).fetchall()
    return [json.loads(facts) | {"id": number} for number, facts in rows]


def compare(old, new):
    """What got better and what got worse from one round to the other, and what is wrong only now."""
    better, worse = [], []
    for name, (words, unit, more, part, least) in METRICS.items():
        a, b = old["metrics"].get(name), new["metrics"].get(name)
        if a is None or b is None or abs(b - a) < max(least, abs(a) * part):
            continue
        text = f"{words}: {a:g} -> {b:g}{' ' + unit if unit else ''}"
        (better if (b > a) == more else worse).append(text)
    known = {one["kind"] for one in old["problems"]}
    broke = [one["text"] for one in new["problems"] if one["kind"] not in known]
    fixed = sorted(known - {one["kind"] for one in new["problems"]})
    return {"from": old.get("id"), "to": new.get("id"), "from_version": old["version"], "to_version": new["version"],
            "better": better + [f"no longer {kind}" for kind in fixed], "worse": worse, "broke": broke}


def usual(game, headset, before=None, count=8):
    """The middle value of each number in the last good rounds of a game: one odd round does not move it."""
    rounds = [one for one in read(game, headset=headset, before=before, limit=count * 2) if one["good"]][:count]
    if len(rounds) < 3:
        return None
    middle = {}
    for name in METRICS:
        values = sorted(one["metrics"][name] for one in rounds if one["metrics"].get(name) is not None)
        if values:
            middle[name] = values[len(values) // 2]
    return {"metrics": middle, "problems": [], "version": f"the last {len(rounds)} good rounds", "id": None}


def verdict(comparison):
    """The last line of a round."""
    if comparison["broke"]:
        return "BROKE: " + "; ".join(comparison["broke"])
    if comparison["worse"]:
        return "worse: " + "; ".join(comparison["worse"])
    if comparison["better"]:
        return "better: " + "; ".join(comparison["better"])
    return "the same"

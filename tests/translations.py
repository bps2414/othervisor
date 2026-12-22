#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks locales/*.json: every language has the same keys as en.json, the same {marks} in each text, and no
text left empty where English has one.

    uv run --no-project python tests/translations.py
"""

import json
import re
import sys
from pathlib import Path

LOCALES = Path(__file__).resolve().parent.parent / "locales"


def marks(text):
    return sorted(re.findall(r"\{\w+\}", text))


def main():
    tables = {path.stem: json.loads(path.read_text(encoding="utf-8")) for path in sorted(LOCALES.glob("*.json"))}
    base = tables["en"]
    problems = []
    for code, table in tables.items():
        problems += [f"{code}: missing {key}" for key in sorted(set(base) - set(table))]
        problems += [f"{code}: extra {key}" for key in sorted(set(table) - set(base))]
        for key in sorted(set(base) & set(table)):
            if marks(table[key]) != marks(base[key]):
                problems.append(f"{code}: {key} has {marks(table[key])}, English has {marks(base[key])}")
            if base[key] and not table[key].strip():
                problems.append(f"{code}: {key} is empty")
    for line in problems:
        print(line)
    print(f"translations: {len(tables)} languages, {len(base)} texts, {len(problems)} problems")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())

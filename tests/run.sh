#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The tests on the PC: see tests/run.py.
exec python3 "$(dirname "$0")/run.py" "$@"

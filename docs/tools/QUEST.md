# Headset tools

Drive the app over `adb`, without wearing the headset.

| Tool | What it does |
|---|---|
| `tools/quest/wait.py` | waits for the headset, wakes it and keeps it on; `--release` gives sleep back |
| `tools/quest/hands.py` | presses buttons, points at the panel, takes photos |
| `tools/quest/lines.py` | plays the PS5 and checks that straight lines stay straight with the head moving |

```sh
python3 tools/quest/wait.py
python3 tools/quest/hands.py panel at:446,220 photo:panel.png wait:2
```

## Debug properties

Set with `adb shell setprop debug.othervisor.NAME VALUE`:
`hz`, `input`, `hands`, `heat`, `level`, `trace`, `steady`, `parallax`, `sharp`, `wait`, `dump`.
Their handling is in `quest/src/main.cpp`.

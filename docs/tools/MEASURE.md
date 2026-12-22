# Measurement tools

Run with `uv run --no-project --with numpy [--with opencv-python-headless] python tools/measure/NAME.py`.
The top of each file says exactly how.

| Tool | Answers |
|---|---|
| `stages.py` | where the delay of each picture goes (headset log with `trace` on) |
| `stalls.py` | why some pictures stay too long on the display |
| `pose_trace.py` | judder, from the pose traces of console and headset |
| `picture_shake.py` | does a still scene shake, from a video dump of the headset |
| `picture_sizes.py` | size of each compressed picture and which are whole |
| `measure_lines.py` | does the picture bend when the head moves, with nobody wearing it |
| `ping.py` | round trip every 10 ms, to see the network's rhythm (Windows) |

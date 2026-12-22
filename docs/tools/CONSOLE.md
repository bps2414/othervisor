# Console tools

For testing with your own console on your network. They need Linux or WSL with the payload SDK and the
Othervisor service running. Each has `--help`.

| Tool | What it does |
|---|---|
| `tools/console/open_game.py` | writes settings, restarts a game, waits and shows its log and the stream state |
| `tools/console/validate.py` | one full round with the fake headset: start, answer the first question, record, close |
| `tools/console/press.py` | presses buttons through the virtual controller |
| `tools/console/screen_probe.py` | records the console screen with the capture code |
| `tools/console/photo.py` | turns a photo of the VR picture taken by the libraries into a PNG |

```sh
python3 tools/console/open_game.py --host PS5_ADDRESS --title TITLE_ID --seconds 60 video=1
python3 tools/console/press.py --host PS5_ADDRESS up cross wait:2 ps:1.2
```

`launch.c` and `screen_probe.c` are the small payloads these tools build and send.

Captures of games are for your own debugging: do not publish or commit them.

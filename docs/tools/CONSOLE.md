# Console tools

For testing with your own console on your network. They need Linux or WSL with the payload SDK and the
Othervisor service running. Each has `--help`.
The commands of [the workbench](WORKBENCH.md) do most of this without typing addresses; these are the parts under them.

| Tool | What it does |
|---|---|
| `tools/console/open_game.py` | writes settings, restarts a game, waits and shows its log and the stream state |
| `tools/console/validate.py` | one full round with the fake headset: start, answer the first question, record, close |
| `tools/console/press.py` | presses buttons through the virtual controller |
| `tools/console/screen_probe.py` | records the console screen with the capture code |
| `tools/console/photo.py` | turns a photo of the VR picture taken by the libraries into a PNG |

```sh
python3 tools/console/open_game.py --title TITLE_ID --seconds 60 video=1
python3 tools/console/press.py up cross wait:2 ps:1.2
```

Add `--host PS5_ADDRESS` for a console that `othervisor.py remember` does not know.

`launch.c` and `screen_probe.c` are the small payloads these tools build and send.

Captures of games are for your own debugging: do not publish or commit them.

# Simulators

## Fake headset

Tests the PS5 side without a Quest.

```sh
uv run --no-project python tools/simulators/fake_headset.py --host PS5_ADDRESS --output video --seconds 30
```

`othervisor.py record` does the same with the console it knows. The fake headset announces itself, joins the session, records `video.h264` or `video.h265`, sends a moving head and hands and
presses the buttons one at a time, and prints rate, losses and delay every second. The console page asks you to
allow it the first time.

## Fake PS5

Tests the headset app without a console.

```sh
ffmpeg -i movie.mp4 -vf scale=2560:1440 -c:v libx264 -bf 0 -g 30 -b:v 20M video.h264
uv run --no-project python tools/simulators/fake_ps5.py video.h264 --host HEADSET_ADDRESS
```

The video must be H.264 or H.265 in Annex B, with no B-frames and frequent whole pictures. It also sends a
440 Hz tone, and rumble while a trigger is pulled. With `--loading BLACK`, a black video of the same size, it plays a game that
loads in the dark, plays, loads again and stops on a picture, without the tone; `othervisor.py pc --loading` makes that video.

# The workbench

One set of tools to build, send, play, measure and find what is wrong, in a terminal and in a page. It is in the source
tree only (`tools/bench/`): the released zip has just the installer.

```sh
python othervisor.py help        # every command, one line each
python othervisor.py app         # the same in a page of this computer
```

Every command takes `--json` (the answer goes to stdout, what it is doing to stderr), ends with 0 when all is well, 1
when not, 2 when asked wrong, 3 when no device was found and 4 when out of time, and has a limit of time that `--limit` changes. On Windows, what needs Linux goes through WSL by itself.

## The devices

```sh
python othervisor.py find                 # the PS5s and headsets around
python othervisor.py remember             # these are mine: from then on no address is needed
python othervisor.py status
```

A device that was not remembered, and whose address was not given with `--host`, is never changed. What is remembered is who the
device is, not its address, in `~/.othervisor`. The headset is found by cable, or by the network after `wifi`.

## Day to day

| Command | What it does |
|---|---|
| `build`, `send` | builds what changed; sends what is different from what the devices have |
| `watch` | does both each time a file is saved |
| `versions`, `rollback` | the last twelve versions built, and back to the last one that worked |
| `test` | the tests of what changed ([TESTS.md](../TESTS.md)) |
| `open`, `close`, `press`, `photo`, `record`, `logs` | one thing on a device. `press --quest` is for the headset, with the words of [QUEST.md](QUEST.md) |
| `games` | your games and the buttons that take each one into VR; kept outside the repository |

## Rounds

`round` builds, sends, opens each game, enters VR, watches it, takes photos, keeps the logs, closes the game and says what got
better, worse or broke since the last round. With no headset it uses the fake one. Whatever happens, the game is closed, the
settings are those of before and the headset sleeps again.

```sh
python othervisor.py games PPSA01234 --name "My game" --press wait:5 cross
python othervisor.py round "My game" --seconds 60
python othervisor.py ab "My game" --b fps=72                       # as it is against fps=72, in turns
python othervisor.py soak "My game" --minutes 45 --with play reopen network sleep
python othervisor.py bisect "My game" --good v0.3.4                 # which commit broke it
python othervisor.py history; python othervisor.py compare 12 15
```

One round at a time uses a console, also from two computers: a note on the console, which ends by itself, says whose
turn it is. Results are in `logs/bench/`, which git ignores.

## When something is wrong

- `logs` and `explain FILE` recognize known faults, say the likely cause and what to try, and give the function and line of a
  crash when that version was built here (`build/symbols/`).
- `report` puts logs, settings, versions, photos and numbers in one zip, with addresses, names and accounts taken out. Look
  inside before sending it.
- Black, frozen, torn or one-eyed pictures are noticed in photos and videos.

## With no device

`pc` opens the real app of the headset in a window, with the real PS5 service and a fake PS5, in a network of its own. Linux or
WSL, with `clang-18`, `ffmpeg`, `libsdl2-2.0-0`, `libfreetype6`, and EGL and OpenGL ES of Mesa.

```sh
python othervisor.py pc
python othervisor.py pc --network weak-wifi --profile quest3         # or --network loss=2,delay=20,jitter=10
python othervisor.py pc --record-motion turn.motion                  # then --motion turn.motion, always the same
python othervisor.py pc --hidden --script panel photo:panel.png      # nobody watching
python othervisor.py pc --loading                                    # a game that loads in the dark, plays, loads again and stops
python othervisor.py pc --flat                                       # the PS5 screen; --profile panel reads the panel up close
python othervisor.py pc --hidden --script ps5:flat wait:2 photo:screen.png ps5:lost wait:3 photo:lost.png   # and ps5:eyes bye back
```

Mouse: aims the right hand; left button pulls its trigger, right button its grip. `W A S D` walk, `Q E` down and up, `Tab` opens the panel,
`Space` and `B` are A and B, `X` and `Y`, `M` the menu, `C` and `V` the stick buttons, arrows and `I J K L` the sticks, `T G F` left trigger and
both grips.

It does not show how anything feels, how fast or how hot a headset gets, or faults of the PS5's graphics chip and
encoder. The other headsets are their published numbers, and not the headsets. The decoder here keeps one picture more
than the one of the headset, so do not measure delay with it.

### The calls of a game

`calls GAME` records on the console what the game asks of the libraries: which function, when, sizes and poses. Not the picture,
the sound, or anything else of the game. `pc --calls FILE` plays it back with the same code of the PS5 libraries, compiled for
the PC. The encoder, memory and graphics chip are stand-ins, and the center focus of the game is off.

It is `calls=SECONDS` in `config.ini` (`ps5/libraries/stream_record.c`), 0 by default, and then nothing of it is there. The
threads of the game never wait for it: with no room, a call is counted as lost. A recording only plays with the version of the
libraries' interface that made it. Recordings stay out of the repository.

## The page

`app` serves the page only to this computer and only to whoever has its address with the token. It runs the commands above, one at
a time, and adds the screens of both devices live, charts of what is happening now, and each round with its log: a click on a chart
goes to that moment in the log. The PS5 screen is not shown live during a command, because both use the same ports.

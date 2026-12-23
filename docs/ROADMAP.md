# Roadmap and known limits

[Português](ROADMAP.pt-BR.md)

No dates are promised.

## Next

- Numbers inside the headset. Today they are only on the TV. An overlay over the game, off by default and turned
  on in the panel, to notice something odd without taking the headset off or reading logs:
  - frames per second the game draws, and the rate of the headset's screen (60 to 120, for example);
  - whether extra frames are being made, and how many pictures were repeated or late;
  - delay from the movement to the picture, and the round trip of the network;
  - data per second, and packets lost;
  - battery and heat of the headset.
- A button in the panel to mark a moment. When something odd happens, press it and keep playing: the log keeps the
  seconds before the panel was opened, with all the numbers above, so it can be found later.

Both stay in the panel, without a new combination on the controllers: they have few buttons and the game needs them.

### The workbench: find, fix and test much faster

Most of the time of a fix goes into opening games on a real console, again and again, into having a headset awake, and
into a person typing addresses, looking at a screen and saying what is there. The aim is to find and fix most things on
a PC in seconds, to let one command (or a coding agent) do the rounds on the devices alone, and to need a person only
for what has to be felt inside the headset.

It is one set of tools with two doors: a command line, which comes first because scripts and agents use it, and a PC app
over the same code, for people. Nothing is done twice. What is in `tools/` today becomes part of it.

In the order that saves the most time:

**1. Devices found by themselves**

- Find the PS5 and the headset on the network, with no address typed. The headset already announces itself; the PS5
  service would answer the same way.
- Remember each device by its identity and not by its address, so a new address from the router changes nothing. Several
  consoles and headsets, each with a name. An address by hand stays possible, for networks that block the search.
- By cable too: the headset by USB, and the PS5 by network cable straight to the PC. The best path that works is chosen,
  and the tool says which one it is.
- One `status` command: what is on, by which path, versions of each part, game open, battery, heat, free space, and what
  is missing to start. It tells early when something is off, asleep, low on battery or on an old version.
- Every tool that asks for `--host` today stops needing it.

**2. One command line**

- One `othervisor` command for all of it: `status`, `build`, `install`, `open`, `close`, `press`, `photo`, `record`, `logs`,
  `test`, `round`, `compare`.
- Answers for people by default and in JSON when asked, clear exit codes, and a time limit on every wait, so an agent
  can use it without somebody watching.
- `round`: build, install, open each game, enter VR, keep the log, a photo of the TV and of the headset and the frames per
  second, close, and compare with the last round. It ends with a short verdict: what got better, worse or broke.
- `watch`: save a file, and only the part that changed is built, sent and restarted.
- Build and send only what changed, and go back to the last version that worked with one command.

**3. A PC environment, with no device**

- Record what a game asks of the fake libraries (calls, sizes, order and times, nothing of the game itself) and play it
  back on a PC. A problem seen once on a console could then be repeated in seconds. Recordings stay out of the repository.
- The headset app in a window on a PC, with mouse, keyboard or a common controller as head and hands, to work on the
  panel, the overlay and the video without a headset.
- The whole path on one PC: fake PS5, service and headset app together, started by one command.
- A bad network on demand: loss, delay, jitter and drops, with ready-made cases (weak Wi-Fi, busy router, cable pulled).
- Other headsets as profiles (screen size, rate, field of view, controllers), to catch what only works on a Quest 2.
- Recorded head and hand movement, played back the same way every time, so two versions can be compared fairly.

**4. The PC app**

- The PS5 screen, the headset view and what the game drew, live and side by side.
- Control both from the PC: the virtual controller on the PS5; buttons, pointing and head on the headset. Record a
  sequence and play it back as a test.
- Live charts of frames, delay, network, battery and heat, and the logs of every part on one clock, with search and
  filters. Clicking a peak in the chart goes to that moment in the logs.
- Settings changed live, with two sets side by side (A/B) and a button to go back.
- Install, update, open and close games, and restore, with a button.
- It starts as a local page, like the installer window, opened only on the PC itself. It becomes a separate app only if
  the page is not enough for the video or the controllers.

**5. Problems that explain themselves**

- One file per problem: logs, settings, versions, photos and the last seconds of numbers, with addresses, names and
  account data removed before it is saved.
- Known faults recognized in the logs, with the likely cause and what to try.
- When a round fails, find which change broke it by testing the versions in between.
- Black, frozen, torn or one-eyed pictures noticed by the tool, without a person looking.
- Crashes with the name of the function and the line, instead of an address.

**6. Tests that do not make anyone wait**

- Run only the tests of what changed while working, side by side, and split the slowest ones. All of them still run
  before a version.
- A history of each game and version (frames, delay, heat, start time), with a warning when a number gets worse.
- Long rounds left alone: 30 minutes or more, suspend and resume, network drops, opening and closing many times.
- A console and a headset left on as a test station, used one at a time so that two rounds never collide.

Limits kept on purpose: a wait always ends, a round never leaves the console without a way back, the headset gets its
sleep back at the end, nothing leaves the local network, and the PC never installs or controls a device that its owner
did not accept once. What the picture feels like in motion, comfort and sound still need a person.

## Before 1.0

- Run the renamed build on a console and a headset: install, the three games, PS5 screen, panel, test and set up,
  uninstall, and the move from the old AnyVR installation.

## Not checked on a device

- How the extra frames look in motion, and the steps against heat.
- Horizon Call of the Mountain for longer than its beginning.
- The picture on the TV on another firmware, when the game opened the TV before we were there.
- The wider spacing of the video on a Wi-Fi that really loses packets: it was measured with a simulated one.
- Beat Saber with a full song, sound and vibration.
- A play session of 30 minutes or more, and headset heat.
- A network drop in the middle of a game (only tested on a PC; once, swapping the console's cable froze it).
- A suspended and resumed game.
- The console's automatic clip recording running at the same time.
- A USB-tethered connection.
- Quest 3, 3S and Pro (controller drawings included).

## Known limits

- One console firmware tried (13.60) and one headset (Quest 2).
- Beat Saber: at 120 it draws 91 to 120 pictures a second. One start stayed black
  until the game was opened again, and the reason is not known.
- Horizon Call of the Mountain is black for about 45 seconds while it loads; the app says so.
- Resident Evil Village draws about 70 pictures a second at most: 60 is its steady rate.
- Menu text in Resident Evil Village is not very sharp.
- One video encoder session: recording features that need the encoder may not work at the same time.
- No password on the web page and no encryption on the stream (see [SECURITY.md](../SECURITY.md)).

## Ideas

- More games, with profiles.
- Other headsets (the protocol does not depend on the Quest).

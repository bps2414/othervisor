# Using Othervisor

[Português](USAGE.pt-BR.md)

## Every time

1. Turn on the PS5 and start homebrew as you usually do. The service starts by itself.
2. Open **Othervisor** on the headset. It shows the PS5 screen.
3. Open a PS VR2 game. When it enters VR, the picture switches to the game.

## Controls

The headset controllers act as PS VR2 Sense controllers in VR and as a DualSense on the PS5 screen.

| On the Quest | On the PS5 |
|---|---|
| A / B | Cross / Circle |
| X / Y | Square / Triangle |
| Triggers | L2 / R2 |
| Grips | L1 / R1 |
| Stick click | L3 / R3 |
| Menu (☰), pressed or held | Options |
| ☰ + left trigger | Create |
| ☰ + B | PS (from VR, goes to the PS5 screen) |
| ☰ + right stick | D-pad (PS5 screen only) |
| ☰ + A | Touchpad button (PS5 screen only) |
| Both sticks clicked with both triggers pulled | Othervisor panel |
| Meta button, held | Recenter the headset (as in any Quest app) |

Holding **Options** also asks the game to recenter, in games that support it. While both triggers are pulled,
a stick click waits a fraction of a second, to tell the panel shortcut from a game press.

In the panel you can make the left stick a D-pad and swap A with B, trigger with grip, or the two sticks.

## The panel

- **PS5**: controls of the console and, with a game in VR, a switch between the game and the PS5 screen.
- **Screen**: size, distance, curve, scenery and frame of the virtual screen. It also applies to games that
  draw outside VR.
- **Picture**: quality level, display rate, sharpness, headset performance, what the TV shows during VR, and what
  you see while a game loads: a dust of light (with a soft sound only the first time a game goes into VR), without sound, or all black.
- **Connection**: network state and **Test and set up**, which checks the Wi-Fi, the console and the network
  and picks a quality level. The version and its updates are here too: see [INSTALL.md](INSTALL.md#update).
- **Numbers**: how the game is going, over it, in the corner you choose or low in the middle. **Simple** shows pictures per second, delay and
  battery; **Everything** adds the display, the network and the heat. **Mark** is for when something odd happens: the logs of
  the PS5 and of the headset keep the last 30 seconds of numbers, and the PS5 keeps a photo of the game.

## The web page

`http://PS5_ADDRESS:9780`, or the shortcut in the Media tab of the PS5. It shows what is playing, delay, frames and
losses, accepts or forgets headsets, changes every setting (for all games or for one game only; what you
do not need to play is under **Advanced**), copies a report for a request for help and shows the logs. It has no password: see [SECURITY.md](../SECURITY.md).

## Comfort and delay

The picture travels over the network, so there is more delay than with a headset wired to the console.
The app redraws each picture for where your head is now, which hides most of it when you look around; hands
and game events still arrive late. Stop if you feel unwell.

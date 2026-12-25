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

The first time a game shows up, the app shows the controllers and lets you try the shortcut once. Each option says what it does under
its name, and a small sign tells the ones a VR game only takes when it is opened again. The time and the battery are always at the top.

- **Home**: whether everything is fine, the PS5 buttons the headset does not have, the switch between the game and the PS5 screen,
  **Recenter**, and **Mark**, for when something odd happens: the logs of the PS5 and of the headset keep the last 30 seconds of
  numbers, and the PS5 keeps a photo of the game.
- **Big screen**: size, distance, curve, scenery and edge of the virtual screen, and the light of the picture on what is around it. It
  also applies to games that draw outside VR.
- **Picture**: quality level, display rate, battery and heat, smooth motion and sharpness.
- **Comfort**: standing or sitting, your height in the game and the tilt of the hands, at once and in every game; what you see while a
  game loads (dark, a dust of light, or light and a soft sound the first time a game goes into VR); and the vibration and sounds of
  the app itself.
- **Controllers**: what each button is on the PS5, lit as you press it, the swaps, the left stick as a D-pad, and the guide again.
- **TV and sound**: what the TV shows during VR, where the sound of the game plays, and **Visitor mode**: the TV with only the game, the
  sound on both, and the guide to the controllers for the next person who puts the headset on.
- **Connection**: network state and **Test and set up**, which checks the Wi-Fi, the console and the network
  and picks a quality level; the meter over the game, basic or full; the version and its updates: see [INSTALL.md](INSTALL.md#update).

The app also tells by itself, in one line under the picture, that a game is still loading and for how long, that the connection dropped
and is coming back, and that the battery of the headset is at 15% and at 5%. While a game loads in the dark, or the panel is open, a small
sign shows on the TV.

## The web page

`http://PS5_ADDRESS:9780`, or the shortcut in the Media tab of the PS5. It shows what is playing, delay, frames and
losses, accepts or forgets headsets, changes every setting (for all games or for one game only; what you
do not need to play is under **Advanced**), copies a report for a request for help and shows the logs. It has no password: see [SECURITY.md](../SECURITY.md).

## Comfort and delay

The picture travels over the network, so there is more delay than with a headset wired to the console.
The app redraws each picture for where your head is now, which hides most of it when you look around; hands
and game events still arrive late. Stop if you feel unwell.

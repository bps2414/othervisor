# Troubleshooting

[Português](TROUBLESHOOTING.pt-BR.md)

Start with `othervisor.py status --host PS5_ADDRESS` and **Test and set up** in the headset panel.

| What you see | What to try |
|---|---|
| "Looking for the PS5" stays | Console on, homebrew running, Othervisor opens from the PS5 home screen; both on the same network, not a guest network. If broadcast is blocked, set the headset address on the page. |
| "This headset needs approval" | Choose **Allow** on the console page. |
| "The app could not open the network" | Another app holds port 9777 (for example the old AnyVR app). Close or remove it, restart the headset. |
| The page does not answer | The service did not start: run `install` again, or restart the console and homebrew. |
| The game says no PS VR2 is connected | Libraries not loaded: `status` must show them as ours and ShadowMount+ global fake libraries on. Close the game completely and start it again. |
| Black or frozen picture | Wait while the game loads. Then turn off extra quality or choose Economy. Check the log on the page. |
| The game does not open | Choose Recommended instead of Maximum; `extra_memory` takes memory from the game. If it still fails, uninstall and open an issue. |
| Stutter, growing delay | Lower the level or `bitrate`; PS5 on a cable; Quest on 5 GHz near the router. Above about 30 Mbit/s the delay can pile up on an ordinary Wi-Fi. |
| Floor too high or low, hands tilted | `height_cm` and `hand_angle`. |
| View drifted off center | Hold Options (in games that support it) or the Meta button. |
| Hybrid game stays on the TV | `headset=always`, or open Othervisor on the headset before the game. |
| adb does not see the Quest | Developer mode, cable, and accept USB debugging inside the headset. |
| "signed with another key" | `adb uninstall dev.othervisor.quest`, then install again. |

## Logs

- The page shows the logs of the last game.
- `othervisor.py log --host PS5_ADDRESS` downloads them into `logs/`.
- `othervisor.py klog --host PS5_ADDRESS` follows the console's kernel log while you reproduce the problem.
- `adb logcat -s Othervisor` shows the headset side.

Logs can contain your network addresses: read them before posting.

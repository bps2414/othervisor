# History

[Português](HISTORY.pt-BR.md)

The project was built under the name AnyVR and renamed Othervisor before publication. It grew in this order,
each step solving what stopped the one before.

1. **Making a game accept VR.** Three libraries with the names a game expects from a PS VR2 (headset, tracker
   and setup dialog), answering that everything is connected and ready.
2. **Seeing the picture.** The game hands its two eyes to the headset library; they are converted and encoded
   with the PS5's video encoder and sent over UDP. The encoder refused its own memory until a buffer meant for
   PS VR2 reprojection was lent to it.
3. **Head and hands.** The headset poses feed the tracker library; prediction and the pose used for each
   picture travel with it, so the app can redraw for where the head is now.
4. **A second engine.** A Unity game hooked things differently (imports inside its own plugins, one eye per
   texture slice, controllers checked in other places).
5. **The PS5 screen.** Capture of the whole console screen and a virtual DualSense, so the headset is useful
   outside VR too.
6. **Comfort.** A warping "jelly" effect was traced to lens correction data changing after it was read; the
   work moved to the graphics processor. Sub-pixel jitter from antialiasing is now removed by the app.
7. **Product.** Web page, panel in the headset, pairing, connection test, installer, three languages.

The measured numbers along the way are in [ARCHITECTURE.md](ARCHITECTURE.md).

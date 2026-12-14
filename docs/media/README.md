# README pictures

`panel-*.gif` and `settings-*.png`, each in a light and a dark version, are made by `tools/make-media.py` from a demo build:

```powershell
cmake -S . -B build-demo -A x64 -DAUDIOSWITCH_DEMO=ON
cmake --build build-demo --config Release
python tools/make-media.py build-demo\Release\AudioSwitch.exe
```

It needs Python 3.9 or later with Pillow 9.1 or later (`pip install pillow`).

The demo build (`src/Demo.h`) leaves your PC alone, so it can run next to the AudioSwitch you use every day:

- It shows made-up devices, and switching only changes which of them is current.
- It never opens the microphone: a script says the words.
- It registers no shortcuts.

The panel is recorded off screen frame by frame and put on a backdrop with the shortcut and the spoken words. The Settings window shows up on screen for a moment while it's captured.

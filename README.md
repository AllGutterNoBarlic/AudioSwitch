# AudioSwitch

[![Build](https://github.com/AllGutterNoBarlic/AudioSwitch/actions/workflows/build.yml/badge.svg)](https://github.com/AllGutterNoBarlic/AudioSwitch/actions/workflows/build.yml)
[![Latest release](https://img.shields.io/github/v/release/AllGutterNoBarlic/AudioSwitch)](https://github.com/AllGutterNoBarlic/AudioSwitch/releases/latest)
[![MIT License](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

Switch your Windows speakers, headphones and microphone with one shortcut and one word.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/media/panel-dark.gif">
    <img src="docs/media/panel-light.gif" width="492" alt="Holding Win + Shift + A shows a panel with the current playback device and microphone. Saying “switch” moves playback from Headphones to Speakers, then “mic” moves the microphone, each with a check mark.">
  </picture>
</p>

Hold **Win + Shift + A**. A small panel shows what you're using right now and what's next. Say **"switch"** to change the playback device, or **"mic"** to change the microphone. You see the change and hear a short chime. Let go of the key and the panel fades out.

AudioSwitch is a single small program with nothing to install. It sits in the notification area and uses no CPU and only a few MB of memory while you're not using it.

## Features

- **Hold to talk.** The microphone is open only while you hold the shortcut, plus a moment to finish a word. A quick tap instead listens for five seconds without holding.
- **Visual and audible confirmation.** The panel appears on the screen you're working on and follows your Windows light/dark theme and accent color. You get a chime, the device name read aloud, or silence.
- **Made for two devices.** Pick the two (or more) devices you switch between, and "switch" moves to the next one. If you pick none, it cycles through everything that's connected.
- **Say a device by name.** Say the name shown in the panel, or a nickname you give a device, to switch straight to it. A headset's name switches its speaker and microphone together.
- **A natural voice, if you want one.** Instead of the Windows voice, device names can be read by a small AI voice that runs on your PC, with ten voices to choose from. One 49 MB download, then it works offline.
- **Shortcuts without voice.** Optional keys switch playback or the microphone straight away, with no panel to hold open.
- **Offline.** Speech is recognized by the engine built into Windows. Nothing you say is sent anywhere.
- **Light.** Native C++ and Win32, no framework, no runtime, no background polling. The speech engine is loaded only when it's needed and released after 30 seconds.

## Install

1. Download `AudioSwitch-x64.zip` (or `AudioSwitch-ARM64.zip`) from [Releases](../../releases) and unzip it wherever you like.
2. Run it. Settings opens the first time so you can tick the devices you switch between.
3. Leave **Start with Windows** on if you want it always ready.

AudioSwitch isn't code-signed, so the first time you run it Windows may say it protected your PC. Choose **More info**, then **Run anyway**. To check that your download is the one built here, compare its hash with `SHA256SUMS.txt` from the same release:

```powershell
Get-FileHash AudioSwitch-x64.zip
```

It runs as you, without administrator rights, and needs no installer.

To make it portable, put an empty `settings.ini` next to `AudioSwitch.exe`; settings are then kept there instead of in `%APPDATA%\AudioSwitch`.

Requires Windows 10 or 11 (x64 or ARM64).

## Using it

| Do this | What happens |
| --- | --- |
| Hold **Win + Shift + A** | The panel shows your playback device and microphone and starts listening |
| ...and say **"switch"** | Playback moves to the next device |
| ...and say **"mic"** | The microphone moves to the next device |
| ...and say **"both"** | Both move |
| ...and say a device name | That device becomes the default |
| ...and say **"cancel"** | The panel closes |
| ...and say **"settings"** | Settings opens |
| Tap **Win + Shift + A** | Same, but it listens for 5 seconds without holding. Tap again to close it |
| Click a row in the panel | Playback or the microphone moves to the next device. The gear opens Settings |
| Click the tray icon | Pick a device directly, switch, turn voice on or off, open Settings |

The playback and microphone words can be changed in Settings. The defaults are:

- Playback: *switch, swap, output, switch output*
- Microphone: *microphone, mic, input, switch microphone, switch mic*

These always work too:

- Both: *both, switch both*
- Close: *cancel, never mind, close*
- Settings: *settings, open settings*

When you switch the microphone, the panel keeps listening on the new one.

## Settings

Open Settings with the gear in the panel, from the tray menu, or with `AudioSwitch.exe --settings`. Every change applies as soon as you make it.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/media/settings-dark.png">
    <img src="docs/media/settings-light.png" width="608" alt="The Settings window: ticked playback devices and microphones, and the shortcuts.">
  </picture>
</p>

- **Playback and Microphone.** Tick the devices to switch between. To give a device a nickname, hover it and click the pencil (or press F2). A nickname is also a voice command.
- **Shortcuts.** The panel's shortcut is Win + Shift + A; the playback and microphone shortcuts start unset. Click a shortcut and press the keys you want. Backspace removes it and Esc cancels. A shortcut needs Ctrl, Alt or Win, except F1 to F24, Pause, Scroll Lock and Insert, which work alone.
- **Voice.** Turn voice commands on or off, and change the words. Separate words with commas.
- **Sound.** A chime, the device name read aloud, or nothing. You hear your choice as you pick it.
- **Natural voice.** With Say name, reads names in an AI voice instead of the Windows voice, and **Speaking voice** picks which one. See [Natural voice](#natural-voice).
- **Panel.** At the bottom or the top of the screen, or off.
- **Switch calls too.** Also moves the device apps use for calls, so Teams, Discord and the like follow you. On by default.

Settings follows your Windows light or dark mode and accent color, and works with the keyboard (Tab, arrow keys, Space).

### Accessibility

- **Screen readers.** Settings describes itself through UI Automation, the interface Narrator, NVDA and JAWS read: devices are check boxes, shortcuts are buttons, the switches are toggle switches, the words are text fields, and Sound and Panel are radio buttons. Hints and errors, such as "press the keys you want", are read out when they appear.
- **Contrast themes.** With a Windows contrast theme on, Settings, the panel and the tray icon use the theme's colors.
- **Keyboard.** Everything works without a mouse, and the shortcuts that switch devices work from any app.

Settings are saved in `%APPDATA%\AudioSwitch\settings.ini`. It's a plain text file you can edit while AudioSwitch is closed.

## Command line

A second `AudioSwitch.exe` passes the command to the one that's already running, so these work from scripts, Stream Deck buttons or desktop shortcuts:

| Option | Does |
| --- | --- |
| `--switch-output` | Switch to the next playback device |
| `--switch-input` | Switch to the next microphone |
| `--show` | Show the panel with the current devices |
| `--settings` | Open Settings |
| `--exit` | Close the running AudioSwitch |
| `--log` | Write a log to `%TEMP%\AudioSwitch.log` (when starting AudioSwitch, not while it's running) |

## Speech recognition

AudioSwitch uses the offline speech recognizer that comes with Windows (the engine behind Windows Speech Recognition). It needs no account, no download and no internet connection. The default words are English; if your Windows speech language is another one, change the words in Settings.

Microsoft has removed the Windows Speech Recognition app from recent versions of Windows 11 in favor of Voice Access. If the recognizer isn't available on your PC, the panel says so, and everything else still works: set the playback and microphone shortcuts in Settings, or use the tray menu.

If recognition is unreliable, use words that sound different from each other, and keep the microphone you're switching away from connected until you've finished speaking.

## Natural voice

The Windows voice reads device names clearly, but it sounds robotic. Turn on **Natural voice** in Settings (it appears when Sound is set to Say name) to hear them in a natural voice instead, from [Kitten TTS 2 nano](https://huggingface.co/KittenML/kitten-tts-2-nano), an AI text-to-speech model small enough to run on any PC. **Speaking voice** chooses from its ten voices (Danny, Edith, Eleanor, Grace, Iris, Martha, Max, Otis, Serena and Vincent; Martha unless you pick another), and you hear the one you pick.

- **One download, then offline.** Turning it on downloads 49 MB from Hugging Face, PyPI and GitHub (114 MB on ARM64, where ONNX Runtime comes in a larger package). Each file is checked against a SHA-256 hash built into AudioSwitch. A dropped connection is tried again three times, over about a minute. After that nothing is downloaded or sent.
- **No cost while idle.** Names are spoken from clips made ahead of time: when you turn it on or pick a voice, when a device appears and when you rename one. Making them takes a second or two, in a separate low-priority process that then exits, so AudioSwitch itself never loads the model. A clip takes about 50 KB a second.
- **Sounds even.** Every clip is made equally loud, about as loud as the Windows voice. A message of several parts, such as "Couldn't switch to Speakers" or a headset's speaker and microphone switched together, is joined from clips the first time; after that it has a clip of its own, so it flows as one sentence.
- **Needs the Visual C++ runtime.** ONNX Runtime, which runs the model, needs the [Microsoft Visual C++ Redistributable](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist). Most PCs have it; if yours doesn't, Settings says so.
- **English.** The voices read English. Names in other languages or with unusual spellings are guessed at; a nickname spelled the way it sounds fixes them.
- **Removing it.** Turn it off, and Settings offers to delete its files. They are in `%LOCALAPPDATA%\AudioSwitch\Voice`, or the `Voice` folder next to a portable `AudioSwitch.exe`.

If something goes wrong, such as a failed download, the setting says what happened, and the Windows voice speaks until it's fixed. It doesn't make new clips while AudioSwitch runs as administrator.

## Troubleshooting

- **The shortcut does nothing.** Another app may already use it; AudioSwitch says so when it starts. Pick another in Settings.
- **Clicking a row says "No other playback device to switch to".** Only one device is ticked for it in Settings. Tick the devices to switch between, or untick them all to go through everything that's connected.
- **Calls stay on the old device.** Turn on **Switch calls too**. A call app set to one particular device, rather than to the Windows default, keeps using that one.
- **My antivirus blocks it.** New programs that aren't code-signed are sometimes flagged by mistake. Check the download against `SHA256SUMS.txt` (see [Install](#install)), and report the false positive to your antivirus maker.
- **Something else.** Start it with `AudioSwitch.exe --log` (close the running one first) and look at `%TEMP%\AudioSwitch.log`, or [open an issue](../../issues/new/choose).

## Uninstall

1. In Settings, turn off **Start with Windows**.
2. Close AudioSwitch from its tray menu (**Exit**).
3. Delete `AudioSwitch.exe`, and the folders `%APPDATA%\AudioSwitch` (settings) and `%LOCALAPPDATA%\AudioSwitch` (the natural voice, if you downloaded it).

## Privacy

- The microphone is open only while the panel is listening. The Windows microphone indicator in the taskbar shows only for that time.
- Audio is processed on your PC by Windows and is never recorded or sent anywhere.
- AudioSwitch makes no network connections, except to download the natural voice when you turn it on (and again only if its files are deleted or damaged).

## Building

You need Visual Studio 2022 (or the Build Tools) with the **Desktop development with C++** workload, and CMake 3.21 or later. For ARM64, also add the MSVC ARM64 build tools in the Visual Studio Installer.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
build\Release\AudioSwitchTests.exe
```

For ARM64, use `-A ARM64`. Tests that need the speech recognizer can be skipped with `AudioSwitchTests.exe --no-voice`.

To run a build next to the copy you use every day, configure it with `-DAUDIOSWITCH_DEV_INSTANCE=ON`. It then has its own settings folder (`%APPDATA%\AudioSwitch Dev`), startup entry and instance lock. In such a build, setting the `AUDIOSWITCH_THEME` environment variable to `light`, `dark` or `contrast` overrides the Windows theme (`contrast` shows the Aquatic contrast theme).

The app icon is generated by `tools/make-icon.ps1`.

The pictures in this README come from a demo build with made-up devices; see [docs/media](docs/media/README.md) to make them again.

### How it works

| Part | File |
| --- | --- |
| Default device switching (the `IPolicyConfig` interface Windows itself uses) | `src/AudioDevices.cpp`, `src/PolicyConfig.h` |
| Which device comes next | `src/DeviceCycle.cpp` |
| Hold, tap and hands-free listening | `src/App.cpp` |
| Speech recognition (SAPI, in-process, command grammar) | `src/Voice.cpp` |
| The panel (Direct2D on a layered window) | `src/Overlay.cpp` |
| The Settings window (drawn with Direct2D in the Windows 11 style) | `src/SettingsWindow.cpp` |
| What screen readers see of it (UI Automation) | `src/SettingsAccessibility.cpp` |
| Chimes (synthesized in memory) and spoken names | `src/Feedback.cpp` |
| Natural voice: download, clips and playback | `src/NaturalVoice.cpp` |
| Natural voice: text to phonemes (a port of misaki's English rules, with a tiny model for unknown words) | `src/Pronounce.cpp`, `src/TinyBart.cpp` |
| Natural voice: speech (ONNX Runtime, in `AudioSwitch.exe --voice-render`) | `src/KittenVoice.cpp` |
| Settings file and Start with Windows | `src/Settings.cpp` |

`IPolicyConfig` is not a documented API, but it has been stable since Windows 7 and is what most audio switchers use.

## Contributing

Bug reports and ideas are welcome in [Issues](../../issues). To report a security problem privately, see [SECURITY.md](SECURITY.md). Changes in each release are listed in [CHANGELOG.md](CHANGELOG.md).

## License

AudioSwitch is [MIT](LICENSE) licensed. Its pronunciation code is ported from misaki and Kitten TTS (Apache-2.0); see [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt). The natural voice, downloaded only if you turn it on, is made of [Kitten TTS](https://github.com/KittenML/KittenTTS) (Apache-2.0), dictionaries from [misaki](https://github.com/hexgrad/misaki) (Apache-2.0) and [ONNX Runtime](https://github.com/microsoft/onnxruntime) (MIT, whose headers are in `third_party/onnxruntime`).

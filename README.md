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

Hold **Win + Shift + A** and a small panel shows your playback device and microphone. Say **"switch"** or **"mic"** to change them, or click one. Let go and the panel fades away.

It's one small program that sits in the notification area, using a few MB of memory and no CPU while you're not using it.

## Download

1. Get `AudioSwitch-x64.zip` from [Releases](../../releases/latest) (`AudioSwitch-ARM64.zip` for an ARM PC).
2. Unzip it anywhere and run `AudioSwitch.exe`. There's nothing to install.
3. In the Settings window that opens, tick the devices you switch between.

It needs Windows 10 or 11. AudioSwitch isn't code-signed, so Windows may say it protected your PC: choose **More info**, then **Run anyway**.

## Using it

| Do this | What happens |
| --- | --- |
| Hold **Win + Shift + A** | The panel shows and listens while you hold |
| Tap **Win + Shift + A** | The panel listens for 5 seconds. Tap again to close it |
| Say **"switch"** | Playback moves to the next device |
| Say **"mic"** | The microphone moves to the next device |
| Say **"both"** | Both move |
| Say a device's name | That device is used |
| Say **"cancel"** or **"settings"** | The panel closes, or Settings opens |
| Click a row in the panel | It moves to the next device. The gear opens Settings |
| Click the tray icon | Pick a device, switch, or open Settings |

A chime confirms each switch.

## Settings

Open Settings with the gear in the panel or from the tray menu. Changes apply straight away.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/media/settings-dark.png">
    <img src="docs/media/settings-light.png" width="608" alt="The Settings window: ticked playback devices and microphones, and the shortcuts.">
  </picture>
</p>

- **Devices.** Tick the ones to switch between; with none ticked it goes through all of them. Click a device's pencil (or press F2) to give it a nickname, which you can also say.
- **Shortcuts.** Change the panel's shortcut, or add keys that switch playback or the microphone without the panel.
- **Voice.** Turn voice commands off, or change the playback and microphone words.
- **Sound.** A chime, the device name read aloud, or nothing.
- **Panel.** At the bottom or top of the screen, or off.
- **Switch calls too.** Also moves the device that Teams, Discord and other call apps use.

Settings works with the keyboard and screen readers, and follows your light, dark or contrast theme.

## Natural voice

Set **Sound** to **Say name** and turn on **Natural voice** to hear device names in a natural AI voice ([Kitten TTS](https://huggingface.co/KittenML/kitten-tts-2-nano)), with ten voices to pick from.

It's a one-time 49 MB download (114 MB on ARM64), checked against hashes built into AudioSwitch, and it runs offline on your PC after that. It needs the [Visual C++ Redistributable](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist), which most PCs already have. Turn it off and Settings offers to delete its files.

## Privacy

- The microphone is on only while the panel is listening.
- Windows recognizes your speech offline. Nothing is recorded or sent anywhere.
- AudioSwitch goes online only to download the natural voice, if you turn it on.

## Troubleshooting

- **Voice commands don't work.** They use the speech recognizer built into Windows, which some recent Windows 11 PCs don't have. Click the panel, use the tray menu or set shortcuts instead. For a language other than English, change the words in Settings.
- **The shortcut does nothing.** Another app may already use it, and AudioSwitch says so when it starts. Pick another in Settings.
- **"No other playback device to switch to."** Tick a second device in Settings.
- **Calls stay on the old device.** Turn on **Switch calls too**. A call app set to one particular device keeps using it.
- **Your antivirus blocks it.** New programs without a code signature are sometimes flagged by mistake. Check your download against `SHA256SUMS.txt` on the release page with `Get-FileHash AudioSwitch-x64.zip`.
- **Something else?** [Open an issue](../../issues/new/choose).

## More

- **Command line.** `--switch-output`, `--switch-input`, `--show`, `--settings` and `--exit` control the running AudioSwitch, for scripts and Stream Deck buttons. Starting it with `--log` writes `%TEMP%\AudioSwitch.log`.
- **Portable.** Put an empty `settings.ini` next to `AudioSwitch.exe` to keep settings there instead of in `%APPDATA%\AudioSwitch`.
- **Uninstall.** Turn off **Start with Windows** in Settings and choose **Exit** in the tray menu. Then delete `AudioSwitch.exe`, `%APPDATA%\AudioSwitch` and `%LOCALAPPDATA%\AudioSwitch`.
- **Build it yourself, or help.** See [CONTRIBUTING.md](CONTRIBUTING.md). Security problems go to [SECURITY.md](SECURITY.md), and the [changelog](CHANGELOG.md) lists what's new.

## License

[MIT](LICENSE). The natural voice uses Kitten TTS, misaki and ONNX Runtime; see [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

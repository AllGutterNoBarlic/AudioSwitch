# Changelog

## Unreleased

- The ARM64 download is no longer offered.

## 1.0.1 (2026-12-15)

The first public release, with fixes from a full review.

- Clicking a row in the panel without moving the mouse first keeps the panel open while the pointer is on it, as hovering does.
- A panel that's showing moves with display, scaling and taskbar changes.
- With **Say name**, AudioSwitch no longer acts on hearing itself say a device name.
- Voice commands set themselves up again if that fails once, and listening follows the default microphone when it's changed outside AudioSwitch. A microphone that stops now says so, instead of always pointing to privacy settings.
- A switch is no longer reported as failed when only the calls device couldn't be changed.
- Starting AudioSwitch right after `--exit` starts it, instead of doing nothing. `--exit` returns once it has closed.
- The tray icon comes back by itself if Windows drops it.
- Shortcuts typed into `settings.ini` by hand follow the same rules as Settings.
- Settings: holding Space no longer flips a switch over and over, a tap on a device's rename pencil works with touch and pen, and recording a shortcut from a screen reader brings Settings to the front.
- Natural voice: its helper ends with AudioSwitch, it doesn't run while AudioSwitch runs as administrator, and its files get more checks.
- Adapter names like "3-in-1 Dock" keep their number.
- Built with Control Flow Guard and CET shadow stack support.

## 1.0.0 (2026-12-14)

The first release.

- Hold or tap **Win + Shift + A** to see your playback device and microphone, then say "switch", "mic", "both" or a device's name, or click a row.
- Switch between the devices you tick in Settings, or through everything that's connected.
- Optional shortcuts that switch playback or the microphone straight away.
- A chime, the device name read aloud, or silence. Optionally a natural AI voice that runs on your PC, with ten voices, after one 49 MB download.
- Settings in the Windows 11 style, with light, dark and contrast themes, full keyboard use and screen reader support.
- Command line options for scripts and Stream Deck buttons.
- x64 and ARM64 builds.

# Security

## Reporting a problem

Please don't open a public issue for a security problem. Report it privately instead: on the repository's **Security** tab, choose **Report a vulnerability**.

Fixes go into the latest release; older versions aren't updated.

## What AudioSwitch does that matters for security

- It runs as you, with no administrator rights, and changes only your default audio devices, its own settings and the **Start with Windows** entry in your registry (`HKCU\...\Run`).
- It makes no network connections unless you turn on **Natural voice**. Then it downloads ONNX Runtime and the Kitten TTS model over HTTPS from Hugging Face, PyPI and GitHub, and checks each file against a SHA-256 hash built into the program before using it.
- The voice runs in a separate copy of `AudioSwitch.exe` started with `--voice-render`, at below-normal priority, which exits when it's done.
- Speech is recognized offline by Windows. Nothing you say is recorded or sent.

Release downloads come with `SHA256SUMS.txt`, so you can check a zip with `Get-FileHash AudioSwitch-x64.zip`.

"""Makes the README's GIFs and screenshots (docs/media) from a demo build.

    cmake -S . -B build-demo -A x64 -DAUDIOSWITCH_DEMO=ON
    cmake --build build-demo --config Release
    python tools/make-media.py build-demo\\Release\\AudioSwitch.exe

Needs Windows and Python 3.9+ with Pillow. The demo build shows made-up
devices, never changes the PC's audio setup, never opens the microphone and
takes no shortcuts, so it runs fine next to an everyday AudioSwitch. Its
panel is recorded off screen; only the Settings window shows up for a moment.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

ROOT = Path(__file__).resolve().parent.parent
MAIN_CLASS = "AudioSwitch.Main.7C1F3A.Dev"
SETTINGS_CLASS = "AudioSwitch.Settings"
WM_HOTKEY = 0x0312
SCALE = 2  # the panel is drawn at 192 DPI and the GIFs shown at half size

# The demo build's devices (src/Demo.cpp).
HEADPHONES = "{0.0.0.00000000}.{demo-headphones}"
SPEAKERS = "{0.0.0.00000000}.{demo-speakers}"
HEADSET_MIC = "{0.0.1.00000000}.{demo-headset-mic}"
MICROPHONE = "{0.0.1.00000000}.{demo-microphone}"

THEMES = {
    "dark": {
        "stage": (32, 39, 49),
        "key": (255, 255, 255, 20),
        "key_edge": (255, 255, 255, 46),
        "key_text": (222, 226, 232),
        "accent": (76, 194, 255),
        "on_accent": (0, 0, 0),
        "plus": (140, 150, 162),
        "bubble": (255, 255, 255),
        "bubble_text": (28, 28, 28),
    },
    "light": {
        "stage": (233, 238, 245),
        "key": (255, 255, 255, 255),
        "key_edge": (0, 0, 0, 40),
        "key_text": (40, 44, 52),
        "accent": (0, 95, 184),
        "on_accent": (255, 255, 255),
        "plus": (110, 118, 130),
        "bubble": (32, 32, 32),
        "bubble_text": (255, 255, 255),
    },
}

# ---------------------------------------------------------------------------
# Windows
# ---------------------------------------------------------------------------

user32 = ctypes.WinDLL("user32", use_last_error=True)
gdi32 = ctypes.WinDLL("gdi32")
dwmapi = ctypes.WinDLL("dwmapi")

user32.FindWindowW.argtypes = [wt.LPCWSTR, wt.LPCWSTR]
user32.FindWindowW.restype = wt.HWND
user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.SendMessageW.restype = wt.LPARAM
user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.IsWindowVisible.argtypes = [wt.HWND]
user32.PrintWindow.argtypes = [wt.HWND, wt.HDC, wt.UINT]
user32.GetDC.argtypes = [wt.HWND]
user32.GetDC.restype = wt.HDC
user32.ReleaseDC.argtypes = [wt.HWND, wt.HDC]
user32.GetDpiForWindow.argtypes = [wt.HWND]
user32.SetProcessDpiAwarenessContext.argtypes = [ctypes.c_void_p]
gdi32.CreateCompatibleDC.argtypes = [wt.HDC]
gdi32.CreateCompatibleDC.restype = wt.HDC
gdi32.CreateDIBSection.argtypes = [wt.HDC, ctypes.c_void_p, wt.UINT, ctypes.POINTER(ctypes.c_void_p), wt.HANDLE,
                                   wt.DWORD]
gdi32.CreateDIBSection.restype = wt.HBITMAP
gdi32.SelectObject.argtypes = [wt.HDC, wt.HGDIOBJ]
gdi32.SelectObject.restype = wt.HGDIOBJ
gdi32.DeleteObject.argtypes = [wt.HGDIOBJ]
gdi32.DeleteDC.argtypes = [wt.HDC]
dwmapi.DwmGetWindowAttribute.argtypes = [wt.HWND, wt.DWORD, ctypes.c_void_p, wt.DWORD]

user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # per-monitor v2: real pixels


def wait_for(predicate, timeout, step=0.05):
    end = time.time() + timeout
    while time.time() < end:
        value = predicate()
        if value:
            return value
        time.sleep(step)
    return None


def find_window(pid, class_name):
    found = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def visit(hwnd, _):
        owner = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        name = ctypes.create_unicode_buffer(256)
        user32.GetClassNameW(hwnd, name, 256)
        if owner.value == pid and name.value == class_name and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
            return False
        return True

    user32.EnumWindows(visit, 0)
    return found[0] if found else None


def capture_window(hwnd):
    """The window as Windows draws it, without the invisible resize borders."""
    outer = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(outer))
    frame = wt.RECT()
    dwmapi.DwmGetWindowAttribute(hwnd, 9, ctypes.byref(frame), ctypes.sizeof(frame))  # extended frame bounds
    w, h = outer.right - outer.left, outer.bottom - outer.top

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [("biSize", wt.DWORD), ("biWidth", wt.LONG), ("biHeight", wt.LONG), ("biPlanes", wt.WORD),
                    ("biBitCount", wt.WORD), ("biCompression", wt.DWORD), ("biSizeImage", wt.DWORD),
                    ("biXPelsPerMeter", wt.LONG), ("biYPelsPerMeter", wt.LONG), ("biClrUsed", wt.DWORD),
                    ("biClrImportant", wt.DWORD)]

    header = BITMAPINFOHEADER(ctypes.sizeof(BITMAPINFOHEADER), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    screen = user32.GetDC(None)
    dc = gdi32.CreateCompatibleDC(screen)
    bits = ctypes.c_void_p()
    bitmap = gdi32.CreateDIBSection(dc, ctypes.byref(header), 0, ctypes.byref(bits), None, 0)
    old = gdi32.SelectObject(dc, bitmap)
    user32.PrintWindow(hwnd, dc, 2)  # PW_RENDERFULLCONTENT
    image = Image.frombuffer("RGB", (w, h), ctypes.string_at(bits, w * h * 4), "raw", "BGRX", 0, 1).copy()
    gdi32.SelectObject(dc, old)
    gdi32.DeleteObject(bitmap)
    gdi32.DeleteDC(dc)
    user32.ReleaseDC(None, screen)
    return image.crop((frame.left - outer.left, frame.top - outer.top, frame.right - outer.left,
                       frame.bottom - outer.top)), user32.GetDpiForWindow(hwnd) / 96.0


# ---------------------------------------------------------------------------
# Running the demo build
# ---------------------------------------------------------------------------

def write_settings(exe, sound):
    # A settings.ini next to the exe makes it portable: nothing goes to %APPDATA%.
    text = "\r\n".join([
        "[Shortcuts]", "Hold=Win+Shift+A", "SwitchPlayback=", "SwitchMicrophone=",
        "[Devices]", f"Playback={HEADPHONES}|{SPEAKERS}", f"Recording={HEADSET_MIC}|{MICROPHONE}",
        "[Voice]", "Enabled=1",
        "[Feedback]", f"Sound={sound}", "Overlay=bottom", "SwitchCommunications=1", "",
    ])
    (exe.parent / "settings.ini").write_text(text, encoding="ascii")


def start(exe, env, args=()):
    full = dict(os.environ, **env)
    process = subprocess.Popen([str(exe), *args], env=full)
    if not wait_for(lambda: user32.FindWindowW(MAIN_CLASS, None), 10):
        process.kill()
        sys.exit("The demo build didn't start. Is it a -DAUDIOSWITCH_DEMO=ON build?")
    return process


def stop(exe, process):
    subprocess.run([str(exe), "--exit"], check=False)
    try:
        process.wait(10)
    except subprocess.TimeoutExpired:
        process.kill()


def record_panel(exe, theme, say, folder):
    """Taps the shortcut, lets the demo "hear" the words, and keeps every frame."""
    if user32.FindWindowW(MAIN_CLASS, None):
        sys.exit("A demo or dev AudioSwitch is already running. Close it first.")
    folder.mkdir(parents=True)
    write_settings(exe, "off")
    process = start(exe, {
        "AUDIOSWITCH_THEME": theme,
        "AUDIOSWITCH_DEMO_FRAMES": str(folder),
        "AUDIOSWITCH_DEMO_DPI": str(96 * SCALE),
        "AUDIOSWITCH_DEMO_SAY": ",".join(f"{word}@{ms}" for word, ms in say),
    })
    time.sleep(1.0)
    user32.PostMessageW(user32.FindWindowW(MAIN_CLASS, None), WM_HOTKEY, 1, 0)
    time.sleep(max(ms for _, ms in say) / 1000.0 + 4.0)
    stop(exe, process)


def capture_settings(exe, theme):
    write_settings(exe, "chime")
    process = start(exe, {"AUDIOSWITCH_THEME": theme}, ["--settings"])
    hwnd = wait_for(lambda: find_window(process.pid, SETTINGS_CLASS), 10)
    time.sleep(1.0)
    image, scale = capture_window(hwnd)
    stop(exe, process)
    return image, scale


# ---------------------------------------------------------------------------
# Composing
# ---------------------------------------------------------------------------

def font(name, size):
    return ImageFont.truetype(str(Path(os.environ["WINDIR"]) / "Fonts" / name), size)


def read_index(folder):
    frames, marks = [], []
    for line in (folder / "frames.csv").read_text().splitlines():
        parts = line.split(",")
        if parts[0] == "frame":
            frames.append((float(parts[1]), folder / parts[2], int(parts[3]), int(parts[4]), float(parts[5]),
                           int(parts[6])))
        elif parts[0] == "mark":
            marks.append((float(parts[1]), parts[2], parts[3] if len(parts) > 3 else ""))
    return frames, marks


def load_frame(path, w, h, opacity):
    image = Image.frombuffer("RGBa", (w, h), path.read_bytes(), "raw", "BGRa", 0, 1).convert("RGBA")
    if opacity < 0.999:
        image.putalpha(image.getchannel("A").point(lambda a: round(a * opacity)))
    return image


def keycap_row(colors, pressed, word, word_alpha):
    """The shortcut being held, and the word being said. Returns the image and how wide it is."""
    s = SCALE
    label = font("seguisb.ttf", 15 * s)
    row = Image.new("RGBA", (440 * s, 44 * s), (0, 0, 0, 0))
    draw = ImageDraw.Draw(row)
    x = 0
    dy = 2 * s if pressed else 0
    for i, key in enumerate(["Win", "Shift", "A"]):
        width = max(36 * s, int(draw.textlength(key, font=label)) + 24 * s)
        box = (x, 4 * s + dy, x + width, 38 * s + dy)
        if pressed:
            draw.rounded_rectangle(box, 7 * s, fill=colors["accent"])
            ink = colors["on_accent"]
        else:
            draw.rounded_rectangle(box, 7 * s, fill=colors["key"], outline=colors["key_edge"], width=s)
            ink = colors["key_text"]
        draw.text(((box[0] + box[2]) / 2, (box[1] + box[3]) / 2), key, font=label, fill=ink, anchor="mm")
        x += width
        if i < 2:
            draw.text((x + 12 * s, 21 * s), "+", font=label, fill=colors["plus"], anchor="mm")
            x += 24 * s
    if word and word_alpha > 0:
        bubble = Image.new("RGBA", row.size, (0, 0, 0, 0))
        b = ImageDraw.Draw(bubble)
        text = f"“{word}”"
        speech = font("seguisb.ttf", 16 * s)
        left = x + 28 * s
        right = left + int(b.textlength(text, font=speech)) + 30 * s
        b.rounded_rectangle((left, 3 * s, right, 39 * s), 18 * s, fill=colors["bubble"])
        b.polygon([(left + 2 * s, 15 * s), (left - 8 * s, 21 * s), (left + 2 * s, 27 * s)], fill=colors["bubble"])
        b.text(((left + right) / 2, 21 * s), text, font=speech, fill=colors["bubble_text"], anchor="mm")
        if word_alpha < 1:
            bubble.putalpha(bubble.getchannel("A").point(lambda a: round(a * word_alpha)))
        row.alpha_composite(bubble)
    return row, row.getbbox()[2]


def make_gif(folder, theme, out):
    colors = THEMES[theme]
    frames, marks = read_index(folder)
    if not frames:
        sys.exit(f"No frames in {folder}")
    listen = next(t for t, kind, _ in marks if kind == "listen")
    said = [(t, word) for t, kind, word in marks if kind == "say"]
    heard = [t for t, kind, _ in marks if kind == "said"]
    first, last = frames[0][0], frames[-1][0]
    press_until = heard[-1] + 1100 if heard else listen + 1500

    w, h = frames[0][2], frames[0][3]
    stage_w, stage_h = w + 120 * SCALE, h + 70 * SCALE
    panel_at = ((stage_w - w) // 2, stage_h - h - 6 * SCALE)
    background = Image.new("RGBA", (stage_w, stage_h), colors["stage"] + (255,))

    # Centered for the longest word, so the keys don't move when a word appears.
    _, widest = keycap_row(colors, False, max((word for _, word in said), key=len, default=""), 1.0)
    row_x = (stage_w - widest) // 2
    cache = {}

    def render(t):
        image = background.copy()
        pressed = first - 40 <= t <= press_until
        word, alpha = "", 0.0
        for i, (when, text) in enumerate(said):
            until = said[i + 1][0] if i + 1 < len(said) else press_until + 200
            if when <= t < until:
                word, alpha = text, min(1.0, (t - when) / 120.0)
            elif i + 1 == len(said) and until <= t < until + 160:
                word, alpha = text, 1.0 - (t - until) / 160.0
        image.alpha_composite(keycap_row(colors, pressed, word, alpha)[0], (row_x, 18 * SCALE))
        current = None
        for frame in frames:
            if frame[0] <= t:
                current = frame
            else:
                break
        if current and t <= last + 20:
            when, path, fw, fh, opacity, slide = current
            if path not in cache:
                cache[path] = load_frame(path, fw, fh, opacity)
            image.alpha_composite(cache[path], (panel_at[0], panel_at[1] + slide))
        return image.convert("RGB")

    tick = 40  # ms; browsers slow down anything under 20 ms
    times = [first - 700 + i * tick for i in range(int((last + 900 - first + 700) // tick) + 1)]

    # One palette for the whole animation, from a frame in each phase: no flicker, smaller file.
    picks = [listen + 500] + [t + 400 for t in heard]
    sample = Image.new("RGB", (stage_w, stage_h * len(picks)))
    for i, t in enumerate(picks):
        sample.paste(render(t), (0, stage_h * i))
    palette = sample.quantize(colors=255, method=Image.Quantize.MEDIANCUT)
    images = [render(t).quantize(palette=palette, dither=Image.Dither.NONE) for t in times]
    images[0].save(out, save_all=True, append_images=images[1:], duration=tick, loop=0, optimize=False, disposal=1)
    print(f"{out.name}: {len(images)} frames, {out.stat().st_size // 1024} KB")


def make_screenshot(image, scale, theme, out):
    """The window with rounded corners, a border and a soft shadow, on a transparent background."""
    # PrintWindow leaves the 1-pixel border Windows draws around the window black.
    image = image.crop((1, 1, image.width - 1, image.height - 1)).convert("RGBA")
    radius = 7 * scale
    pad = round(24 * scale)
    big = 4  # draw the corners at 4x and scale down, so they're smooth

    def rounded(fill=None, outline=None):
        layer = Image.new("RGBA" if outline else "L", (image.width * big, image.height * big), 0)
        ImageDraw.Draw(layer).rounded_rectangle((0, 0, layer.width - 1, layer.height - 1), radius * big, fill=fill,
                                                outline=outline, width=big)
        return layer.resize(image.size, Image.Resampling.LANCZOS)

    image.alpha_composite(rounded(outline=(0, 0, 0, 56) if theme == "light" else (255, 255, 255, 34)))
    image.putalpha(ImageChops.multiply(image.getchannel("A"), rounded(fill=255)))
    canvas = Image.new("RGBA", (image.width + 2 * pad, image.height + 2 * pad), (0, 0, 0, 0))
    shadow = Image.new("L", canvas.size, 0)
    ImageDraw.Draw(shadow).rounded_rectangle(
        (pad, pad + round(6 * scale), pad + image.width, pad + image.height + round(4 * scale)), radius, fill=90)
    canvas.putalpha(shadow.filter(ImageFilter.GaussianBlur(round(12 * scale))))
    canvas.alpha_composite(image, (pad, pad))
    canvas.save(out, optimize=True)
    print(f"{out.name}: {canvas.width}x{canvas.height}, {out.stat().st_size // 1024} KB")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("exe", type=Path, help="AudioSwitch.exe from a -DAUDIOSWITCH_DEMO=ON build")
    parser.add_argument("--out", type=Path, default=ROOT / "docs" / "media")
    args = parser.parse_args()
    exe = args.exe.resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    try:
        with tempfile.TemporaryDirectory(prefix="audioswitch-media-") as work:
            for theme in ("dark", "light"):
                folder = Path(work) / f"panel-{theme}"
                record_panel(exe, theme, [("switch", 900), ("mic", 2500)], folder)
                make_gif(folder, theme, args.out / f"panel-{theme}.gif")
                image, scale = capture_settings(exe, theme)
                make_screenshot(image, scale, theme, args.out / f"settings-{theme}.png")
    finally:
        (exe.parent / "settings.ini").unlink(missing_ok=True)


if __name__ == "__main__":
    main()

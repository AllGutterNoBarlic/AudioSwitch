#pragma once

// A build for making the README's screenshots and GIFs (cmake -DAUDIOSWITCH_DEMO=ON,
// see docs/media/README.md). It never touches the PC's audio setup:
//
// - made-up devices stand in for the real ones, and switching only changes
//   which of them is "current";
// - no speech engine and no microphone: words are "heard" on a script, set
//   with AUDIOSWITCH_DEMO_SAY (e.g. "switch@1000,mic@2600": each word starts
//   that many ms after listening does), and the level meter follows it;
// - no shortcuts are registered, so it runs next to an everyday copy;
// - the accent color is the Windows default blue, not this PC's;
// - with AUDIOSWITCH_DEMO_FRAMES set to a folder, every frame of the panel is
//   written there (raw BGRA, premultiplied alpha) and listed in frames.csv,
//   and the panel stays off screen. AUDIOSWITCH_DEMO_DPI draws it at that DPI.

#ifdef AUDIOSWITCH_DEMO

#include "AudioDevices.h"
#include "Voice.h"

namespace demo {

// Devices
void WatchDevices(HWND notifyWnd, UINT notifyMsg);
std::vector<AudioDevice> Devices(Flow flow);
bool Device(const std::wstring& id, AudioDevice& out);
std::wstring DefaultId(Flow flow);
HRESULT SetDefault(const std::wstring& id);
float InputPeak();

// Voice
bool VoiceInit(HWND notifyWnd, UINT notifyMsg);
void VoiceShutdown();
bool VoiceReady();
void VoiceSetPhrases(const std::vector<VoicePhrase>& phrases);
void VoiceStart();
void VoiceStop();
std::vector<VoiceEvent> VoiceTakeEvents();

// The panel. OverlayFrame returns true while frames are being recorded.
UINT OverlayDpi(UINT monitorDpi);
bool OverlayFrame(const BYTE* bits, int width, int height, float opacity, int slide);

}  // namespace demo

#endif

cmake_minimum_required(VERSION 3.21)

project(AudioSwitch
    VERSION 1.0.1
    DESCRIPTION "Switch audio devices with a shortcut and your voice"
    LANGUAGES CXX RC)

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "AudioSwitch is a Windows-only application and builds with MSVC.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Link the C runtime statically so the exe runs on a clean Windows install
# without the Visual C++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

configure_file(src/Version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/Version.h @ONLY)

# ---------------------------------------------------------------------------
# Core: everything that does not draw UI. Shared by the app and the tests.
# ---------------------------------------------------------------------------
add_library(audioswitch_core STATIC
    src/AudioDevices.cpp
    src/DeviceCycle.cpp
    src/Feedback.cpp
    src/Hotkey.cpp
    src/KittenVoice.cpp
    src/MiniJson.cpp
    src/NaturalVoice.cpp
    src/Pronounce.cpp
    src/Settings.cpp
    src/TinyBart.cpp
    src/Util.cpp
    src/Voice.cpp)

target_include_directories(audioswitch_core PUBLIC
    src
    ${CMAKE_CURRENT_BINARY_DIR}/generated)

# ONNX Runtime's C API header, for the natural voice. The runtime itself is
# downloaded when someone turns the voice on, never linked.
target_include_directories(audioswitch_core PRIVATE third_party/onnxruntime)

target_compile_definitions(audioswitch_core PUBLIC
    UNICODE _UNICODE
    WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000006)

option(AUDIOSWITCH_DEMO
    "Build a demo copy with made-up devices and a scripted voice, for the README's screenshots (see docs/media)" OFF)
if(AUDIOSWITCH_DEMO)
    # It runs next to an everyday copy.
    set(AUDIOSWITCH_DEV_INSTANCE ON)
    target_sources(audioswitch_core PRIVATE src/Demo.cpp)
    target_compile_definitions(audioswitch_core PUBLIC AUDIOSWITCH_DEMO)
endif()

option(AUDIOSWITCH_DEV_INSTANCE
    "Build a copy that runs next to an everyday AudioSwitch, with its own settings and startup entry" OFF)
if(AUDIOSWITCH_DEV_INSTANCE)
    target_compile_definitions(audioswitch_core PUBLIC AUDIOSWITCH_DEV_INSTANCE)
endif()

target_compile_options(audioswitch_core PUBLIC
    /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:inline /EHsc /MP
    /sdl /guard:cf  # security checks and Control Flow Guard
    $<$<CONFIG:Release,MinSizeRel>:/GL /Gy /Gw>)

target_link_libraries(audioswitch_core PUBLIC
    ole32 oleaut32 uuid user32 gdi32 shell32 advapi32 winmm sapi winhttp bcrypt)

# The natural voice's text front end and downloader run rarely and briefly:
# build them for size, which keeps the exe small.
set_source_files_properties(src/KittenVoice.cpp src/MiniJson.cpp src/NaturalVoice.cpp src/Pronounce.cpp
    PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release,MinSizeRel>:/O1>")

target_link_options(audioswitch_core INTERFACE
    /guard:cf
    $<$<CONFIG:Release,MinSizeRel>:/LTCG /OPT:REF /OPT:ICF>)
# Hardware-enforced stack protection (CET shadow stacks) where the CPU has it.
if(CMAKE_GENERATOR_PLATFORM STREQUAL "x64" OR (NOT CMAKE_GENERATOR_PLATFORM AND CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64"))
    target_link_options(audioswitch_core INTERFACE /CETCOMPAT)
endif()

# ---------------------------------------------------------------------------
# The app
# ---------------------------------------------------------------------------
add_executable(AudioSwitch WIN32
    src/main.cpp
    src/App.cpp
    src/Graphics.cpp
    src/Overlay.cpp
    src/SettingsAccessibility.cpp
    src/SettingsWindow.cpp
    src/Tray.cpp
    src/AudioSwitch.rc
    src/AudioSwitch.manifest)

# The .rc file finds the icon through the include path.
target_include_directories(AudioSwitch PRIVATE assets)

target_link_libraries(AudioSwitch PRIVATE
    audioswitch_core comctl32 d2d1 dwmapi dwrite shcore uxtheme uiautomationcore delayimp)

# Screen reader support loads only when a screen reader asks for it, and the
# download code only when the natural voice is downloaded.
target_link_options(AudioSwitch PRIVATE
    /DELAYLOAD:UIAutomationCore.dll /DELAYLOAD:winhttp.dll /DELAYLOAD:bcrypt.dll)

# ---------------------------------------------------------------------------
# Tests (console app: `ctest -C Release` or run AudioSwitchTests.exe)
# ---------------------------------------------------------------------------
add_executable(AudioSwitchTests tests/Tests.cpp)
target_link_libraries(AudioSwitchTests PRIVATE audioswitch_core)

enable_testing()
add_test(NAME AudioSwitchTests COMMAND AudioSwitchTests)

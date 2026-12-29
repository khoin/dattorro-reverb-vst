# Dattorro Plate: VST3, AU, CLAP (Claude-Assisted)

Native version of the JSFX plugin. Original Reverb DSP design: Jon Dattorro.
Provided "as is", without warranty of any kind.

## Build

Needs CMake 3.22+, git, and a C++17 compiler (Xcode on macOS, Visual Studio 2022 on
Windows). JUCE and the CLAP extension are downloaded on the first configure.

macOS (VST3, AU, CLAP; Intel and Apple silicon):

    cmake -B build -DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
    cmake --build build --config Release

Windows and Linux (VST3, CLAP):

    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release

Results are in `build/DattorroPlate_artefacts/Release/`.

No compiler needed: push this folder to a GitHub repository. The included workflow
builds all three platforms; download the results from the run's "Artifacts" section.

## Install

| Format | macOS | Windows | Linux |
|---|---|---|---|
| VST3 | `~/Library/Audio/Plug-Ins/VST3` | `C:\Program Files\Common Files\VST3` | `~/.vst3` |
| CLAP | `~/Library/Audio/Plug-Ins/CLAP` | `C:\Program Files\Common Files\CLAP` | `~/.clap` |
| AU | `~/Library/Audio/Plug-Ins/Components` | | |

macOS builds are only ad-hoc signed. If you download one and the host will not load it,
clear the quarantine flag: `xattr -dr com.apple.quarantine <plugin>`.
Giving it to other people properly needs an Apple Developer ID and notarisation.

## Before you distribute it

- Change the company name, manufacturer code, plugin code, bundle ID and CLAP ID in
  `CMakeLists.txt` (and the codes in the workflow's `auval` line). Changing them after
  you have used the plugin in projects breaks those projects.
- Set the About window's name and version at the top of `Source/Editor.cpp`.
- JUCE is dual-licensed: AGPLv3, or the JUCE licence (its free Starter tier has a
  revenue limit). Read https://juce.com/legal/juce-8-licence/ and pick one.

## Differences from the JSFX

- Light theme, Spectrum and the two link buttons are saved with the project but are not
  automatable parameters.
- A mono input, stereo output layout is also supported.

## Tests

`tests/render.cpp` + `tests/compare.js` compare the DSP core with the JSFX (needs the
JSFX test harness, not included). `tests/host.cpp` (`-DPLATE_TESTS=ON`, Linux) loads
the built VST3 and CLAP and drives the editor.

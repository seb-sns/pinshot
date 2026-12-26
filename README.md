# Pinshot

Capture a screenshot, number the things you want to discuss and paste it into a chat.

- **Windows 10/11 x64** — Extract `Pinshot-windows-x64.zip` and double-click
  `Pinshot.exe`. The executable is portable. It captures the monitor under the
  pointer and needs no installer or Python environment.
- **Linux with Hyprland** — Run `./install.sh` once, then launch **Pinshot** from
  the app launcher or run `pinshot`. It captures the focused monitor.

1. Drag to select an area of the frozen screen, or press **Enter** for the entire monitor.
2. Click to place **1**, **2**, **3** and so on. Drag any number to move it.
3. Press **Enter** or **Ctrl+C** to copy and close. Paste into your chat with **Ctrl+V**.

Right-click or press **Ctrl+Z** to remove the last number. **Esc** cancels.
Pinshot keeps the original capture resolution and writes no screenshot file.
The clipboard contains a PNG. On Windows, it also contains a native bitmap.

## Linux setup and tests

The Arch Linux dependencies are `python-gobject`, `python-cairo`, `gtk3`,
`gtk-layer-shell`, `grim`, `wl-clipboard` and `libnotify`. The tool uses Hyprland's
`hyprctl` to identify the focused display. Rerun `./install.sh` to update.

Run `/usr/bin/python3 -m unittest -v` to test with synthetic images. The tests
leave the clipboard untouched. Without a display, GTK tests are skipped. Run
`./scripts/test-linux-headless` to include them using GTK 3’s Broadway backend
and a private socket. Pass a test name to focus on one case, for example
`./scripts/test-linux-headless test_pinshot.EditorTests.test_partial_redraw_matches_full_frame`.

## Building the Windows executable

The native Win32 implementation lives in `windows/`. It uses GDI+ and the Windows
clipboard. Run the following commands from the project root.

On Windows, use Visual Studio C++ build tools, the Windows SDK and CMake.

```powershell
cmake -S windows -B build/windows -A x64
cmake --build build/windows --config Release
```

The result is `build/windows/Release/Pinshot.exe`.

On Linux, use CMake, MinGW-w64 and zip to cross-compile and package the app.

```sh
cmake -S windows -B build/windows -DCMAKE_SYSTEM_NAME=Windows \
  -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ \
  -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows
mkdir -p dist
cp build/windows/Pinshot.exe dist/
zip -j dist/Pinshot-windows-x64.zip dist/Pinshot.exe
```

### Incremental checks on Linux

Run `./scripts/check-windows` for a Release build with CMake and MinGW-w64.
Keep the toolchain on PATH and reuse `build/windows` between edits. This skips
packaging and leaves existing files in `dist` alone.

Run `./scripts/check-windows --smoke` for the clipboard and interaction checks.
This also requires Wine, xvfb-run, xauth, flock and timeout. The script starts
a virtual X display and reuses a dedicated Wine prefix under
`${XDG_CACHE_HOME:-$HOME/.cache}/pinshot/wine`. Budget several hundred MiB
for this cache. It can be removed between test runs.

### Windows smoke test

Build the optional test with `cmake --build build/windows --config Release --target pinshot_smoke`.
From the directory containing both executables, run
`pinshot_smoke.exe --isolated-desktop` on a disposable test desktop at 100% scaling.
**This test takes over the display and replaces the clipboard.** It launches Pinshot,
selects a region, moves a number, undoes another, verifies both clipboard formats
after exit and checks that canceling another capture preserves the clipboard.

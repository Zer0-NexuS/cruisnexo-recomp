# Windows x64 build and demo

Build the example from source, then run `build/windows/RecompHostKitDemo.exe` with its adjacent `SDL3.dll`. The procedural two-player example needs no game files. Arrows move P1, W/S move P2, Home/Guide opens the overlay. Online → Lobby Settings accepts your own HTTPS relay origin. Leave it empty for local/LAN/direct testing. No server, credentials or existing game service is embedded.

## Python build route

Install Python 3.10+ and a Windows-targeting C++20 compiler. The bundled SDK is SDL 3.4.20 and libsodium 1.0.22, x64 MinGW-w64/UCRT. Use LLVM-MinGW or a compatible compiler. For MSVC, rebuild the dependencies for that ABI instead of linking the bundled libsodium archive.

In PowerShell, with LLVM-MinGW on PATH:

```powershell
.\BUILD_WINDOWS.ps1 -Compiler clang++.exe
.\build\windows\RecompHostKitDemo.exe
```

`BUILD_WINDOWS.ps1 -Tests` builds and runs the core/session/UI/bridge tests. Equivalently:

```powershell
python tools/build.py --windows --demo --compiler clang++.exe `
  --sodium-include vendor/windows/include `
  --sodium-library vendor/windows/lib/libsodium.a `
  --sdl-root vendor/windows `
  --sdl-library vendor/windows/lib/libSDL3.dll.a
Copy-Item vendor/windows/bin/SDL3.dll build/windows/SDL3.dll
```

The Python path was executed for native tests and a Windows networking bridge cross-build. `--test --test-name core_tests`, `session_tests`, `ui_bridge_tests` or `ui_tests` builds an individual test; `--all-tests --test` builds the suite. The SDL UI test needs SDL arguments; the networking bridge test does not. Native tests run automatically; Windows cross-builds do not run unless `--run` is given. Native `--sanitize` enables address/undefined-behavior instrumentation. Do not use `--run` for a target your computer cannot execute.

## CMake integration

CMake 3.20+, Python, a C++20 compiler and the selected module dependencies are needed. With a MinGW-w64 toolchain/generator configured:

```powershell
cmake -S . -B out -G Ninja `
  -DCMAKE_CXX_COMPILER=clang++.exe `
  -DRHK_SODIUM_ROOT=vendor/windows `
  -DRHK_SDL_ROOT=vendor/windows
cmake --build out
Copy-Item vendor/windows/bin/SDL3.dll out/SDL3.dll
ctest --test-dir out --output-on-failure
```

Your CMake/toolchain may link compiler runtimes dynamically; provide those DLLs or configure its runtime linkage. This export contains source and the Windows dependency SDK, without a prebuilt demo. CMake itself was unavailable in the delivery environment: its configuration was reviewed, not executed. The validated fallback is `tools/build.py`. See the export's VALIDATION.md for exact execution limits.

Use `add_subdirectory` and link `RecompHostKit::Net`, `::Menu` or `::Overlay`. Set demo/overlay OFF for networking only; for the pure menu model also set `RHK_BUILD_NET=OFF`, requiring neither libsodium nor Python. Retain `assets/menu_fonts.inc` and its license if relocating the SDL source.

Dependencies: SDL https://github.com/libsdl-org/SDL (3.4.20 SDK), libsodium https://github.com/jedisct1/libsodium (1.0.22), Barlow https://github.com/jpt/barlow (OFL), Bun relay image `oven/bun:1.4.4-alpine`. SDK headers/libraries and their licenses are included. Networking uses Windows Winsock/IP Helper/BCrypt/WinHTTP. The editable kit source is independent of the prebuilt third-party SDK; no compiled game cache is required.

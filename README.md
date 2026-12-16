# Cruis'n Exotica D36

<img width="820" height="461" alt="Native_1080p_16by9_Vegas" src="https://github.com/user-attachments/assets/b0d7c0a3-960f-4e76-908b-3b2d6403ac5b" />

Run **cruisn_vulkan_native_d36.exe** from the extracted master Windows ZIP.
Select your supported Cruis'n Exotica 2.4 ROM ZIP when prompted. Both PCs need
the same version for online play. See **ONLINE_PLAY.md** for the lobby flow.

The Windows build uses hardware Vulkan. It keeps the original engine timing,
720p and 1080p internal modes, and the Freeplay preset. Controls → Steering /
Wheel has independent analog sensitivity, calibration and wheel centering.

D36 uses alignment-safe ZIP reads during ROM import. It carries forward D35's
runtime behavior, including the attract camera, score layout and online transport.
Prior qualification records document their original build and test scope.

## Source and rebuild

Edit the master source. Generate the bare source from that tree with
`tools/package_rom_free_source.py --bare`. The bare source includes runtime
code, shaders, optional server code, build scripts, licenses and the defaults
required to build. The master also carries tests, release tools and audit records.

Restore the two original development cache parts with `tools/restore_active_cache.py`
and put the result in `../cache`. The pinned dependencies are recorded under
`config/recovery`. Install the patched SDL SDK into that cache with
`tools/restore_compiled_cache.py --sdk-only`. Extract the network SDK there so
`../cache/net-deps` exists.

Start a release build in an empty output directory:

    python3 tools/build_runtime.py ../cache/windows-build --rom-first --windows-toolchain ../cache/windows-deps --vulkan-sdk ../cache/vulkan-deps/root --sdl-root ../cache/sdl-fixed/windows

The build checks object and shader inputs by content hash. Keep locally imported
ROM regions, generated ROM-derived code, captures and build outputs outside both
source ZIPs. Windows hardware timing and live racing require on-device checks.

For optional hosted play, use `third_party/recomp_hostkit/service/hosting/START_HERE.md`.

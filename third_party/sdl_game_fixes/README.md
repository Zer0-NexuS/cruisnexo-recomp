# Private game runtime patch

This is a private dependency fix for the game. The original pinned SDK is
retained, including its zlib license. No upstream contribution was submitted.

The Vulkan backend resets a global vertex slot each frame while waiting on
an older command-buffer slot. The patch gives each fenced frame separate
vertex storage; swapchain teardown releases it after GPU idle.

Both Windows and Linux private SDKs are built. The exact vertex-upload source
passes a modeled fenced-ownership regression test (not a GPU reproduction).
Actual headless Vulkan video toggles and 240 cursor moves also pass: final menu
pixels are identical and core/synchronization validation reports no errors.
Physical Windows testing remains pending. Evidence: evidence/d7/video and
sdl_vertex_ownership. Build recipes and original/patched hashes are adjacent.

Build: tools/build_sdl_ui_fix.py CACHE --platform linux|windows.
Pass CACHE/sdl-fixed/linux or windows to the game's --sdl-root option.
SDK checkpoint: libfile_465a7c36bbb48191a1b0018d2e904bba (version 0).

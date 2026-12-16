# Overlay, inputs and presentation

A `ui::Menu` page-provider callback returns a `Page`. Rows have stable unique IDs, labels, help, optional values, activation/adjustment callbacks and enabled predicates. Text rows have bounded commit callbacks and may mask sensitive values. The complete example page provider is in `demo/main.cpp`.

The default theme uses the approved dark left panel, condensed Barlow fonts, coral heading/selection stripe, gradient highlight, gold arrows and bottom control strip. Customize `Theme`, borrow a game logo with `SdlOverlay::set_brand`, or implement the small `Painter` interface using Direct3D 11, Vulkan or ImGui. Keep a borrowed logo alive. The supplied baked font is ASCII; unsupported characters become `?`. Supply a different painter/font for localization.

Home or controller Guide toggles the menu. Arrows/D-pad navigate, Enter/A selects, Esc/B returns; mouse selection and wheel navigation work. Text editing supports Ctrl+V/Ctrl+A and SDL text input. Invite fields are bounded and masked. The SDL painter restores render target, logical presentation, viewport, clip, scale, blend and draw color.

`InputMapper` maps a game-defined catalog of up to 32 digital actions into input bits, with two player profiles, keyboard/button/stick/trigger bindings, device selection/hotplug and deadzone. Networking accepts 64 opaque bits; quantize and encode analog axes explicitly in the game's adapter. Route events to the mapper before the menu, including while open. Capture waits for held initiating inputs to release, accepts only the assigned player's controller, swaps duplicate bindings when unambiguous and rejects overlapping swaps. Profiles are schema-checked and atomically replaced. Saved bindings persist; physical device ownership is assigned at startup and can be selected in Controls. Home/Esc/F11 and controller Guide are reserved.

Filters are independent flags: Normal2x, CRT, sharp bilinear and standard bilinear. Zero selects nearest. The pipeline is nearest 2x prescale, optional linear 2x smoothing when combined, sharp integer prescale, final sampling, then CRT scanline/mask modulation. All 16 combinations are tested. `assets/Normal2x.filt` names the built-in pipeline; it does not load arbitrary plugins.

Compose in order:

1. Render the game's correctly sized framebuffer.
2. Upload/draw it through `Presentation` into `fit_viewport`.
3. In original 4:3 mode, draw optional bezel art with `draw_bezel`.
4. Draw `SdlOverlay::spectators(count, aperture)` for the bottom-center eye/count.
5. Draw the overlay menu.

Bezel drawing clips to the four regions outside the aperture, so opaque black centers cannot cover gameplay. Filters never process the bezel or menu. Call presentation/bezel on the window target at unit scale with logical presentation disabled; the menu painter handles/restores its own target state.

The example's bezel is procedural generic artwork. Replace it with your game's texture. Its 4:3 canvas adds decorative vertical space while preserving game geometry. A real port must supply actual native 16:9/original 4:3 layouts, camera/stage bounds, HUD anchors and culling rules. Fitting a viewport cannot create missing background art.

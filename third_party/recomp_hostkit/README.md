# Recomp HostKit 1.1

Reusable **C++20** rollback networking, lobbies, spectators and an overlay menu for native static recompilations. The networking and presentation modules are independent. No CPU interpreter, game images, proprietary game artwork, music or fixed memory addresses are included.

Build **Rollback Arena**, the included complete two-player integration example, for Windows x64: arrows move P1, W/S move P2, and **Home** or controller **Guide** opens the overlay. Use Home → Online Play for LAN, direct connections or your own hosted HTTPS/WSS service. Its small procedural paddle game makes deterministic behavior easy to verify.

Start with docs/FRIEND_CONNECTION.md and include/recomp_hostkit/online_ui.hpp to bind your existing UI.

## Components

| Target | Purpose | Dependencies |
|---|---|---|
| `RecompHostKit::Net` | Snapshots, prediction, rollback, confirmed outputs, encrypted UDP, LAN discovery, Windows hosted client | C++20, libsodium |
| `RecompHostKit::Menu` | Page/row model, navigation, edits, callbacks and theme | C++20 only |
| `RecompHostKit::Overlay` | SDL3 painter, fonts, controller remapping, filter/presentation helpers | Menu, SDL3 |
| `service/relay.ts` | Deployable lobby directory and encrypted packet relay | Bun |

A port supplies deterministic `reset`, `save`, `load`, `step` and a framebuffer renderer. `callback_game.hpp` wraps existing recomp entry points. Use `Game` directly when a class is more convenient. A different Direct3D, Vulkan or ImGui frontend implements the small `ui::Painter` interface.

See [integration](docs/INTEGRATION.md), [network protocol and security](docs/NETWORK.md), [menu and presentation](docs/OVERLAY.md), [Windows build instructions](docs/BUILD.md), and [service deployment](service/README.md). Tests and their exact execution limits are recorded in `../VALIDATION.md`.

This is reusable host infrastructure, not an automatic conversion of arbitrary games into deterministic rollback. Every new game's state serialization, timing, input encoding, audio and side effects must satisfy the adapter contract and pass a two-instance synchronization test.

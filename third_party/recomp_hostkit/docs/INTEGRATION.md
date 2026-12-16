# Integrating a static recomp

The modules are independent: `RecompHostKit::Net` needs C++20/libsodium, `RecompHostKit::Menu` needs C++20 only, and `RecompHostKit::Overlay` adds SDL3. A port keeps its translated native CPU/game implementation; this kit adds no CPU interpreter.

## Game adapter

Implement `net::Game`, or use the concrete `CallbackGame` wrapper to bind existing native functions. The four required callbacks are validated. Their closures must own or safely reference one isolated engine instance.

| Operation | Required behavior |
|---|---|
| `reset(seed)` | Reset into an agreed match entry state, normally character select; seed every causal RNG. |
| `save()` | Return canonical versioned state bytes, without pointers or padding. |
| `load(bytes)` | Restore exactly, without audio playback, file writes or external input. |
| `step({p1,p2})` | Advance one original logic tick and return audio/effect descriptions. |
| `predict(player, previous)` | Optional; hold previous by default. Clear relative mouse deltas and one-shot commands when predicting. |

`demo/arena.cpp` is a working reference: fixed-point collision logic, seeded RNG, explicit little-endian 64-byte snapshots and deterministic audio oscillator state. Its complete frontend is `demo/main.cpp`.

Include all future-affecting state: CPU register/status banks, RAM, interrupts, DMA/video latches that affect logic, scheduler/timer phase, input buffers, RNG and audio-driver/chip/decoder phase. Include equivalent native variables for devices replaced by HLE. Do not serialize GPU/SDL objects, sockets, handles, wall time or menu state. Rebuild derived render caches after loading.

`Session(snapshot_limit)` and `Machine` default to 8 MiB per snapshot and accept up to 64 MiB. Rollback retains 14 snapshots; measure save/restore cost and memory use for each port. Each tick may return at most 16,384 interleaved S16 samples and 256 small effects. Inputs are two opaque 64-bit words: decode only the game's documented bits/quantized axes, never host pointers or commands.

## Compatibility identity

Pass `fingerprint(Identity{...})` a unique game ID, snapshot/input schema IDs, hashes of translated game code and game data, rules hash, and exact rational tick rate. The kit adds its generated causal-source revision. `tools/fingerprint.py` runs before builds and updates headers only when source changes. The example's game-source hash is generated too.

For a real port, hash its generated code, gameplay patches, timing-sensitive compiler settings and actual game-file contents. A displayed version string is insufficient. Version 2.32/2.35, hidden characters, bug fixes and gameplay-affecting widescreen bounds belong in this identity. Filters do not. Lock causal settings while connected; reconnect with a new identity if rules change. Players and spectators must match.

## Session flow

1. Call `poll(monotonic_ms)` regularly on the simulation thread. The first call accepts any monotonic clock origin.
2. Use `host(factory, fingerprint, config, port, name)` for UDP, or `host_relay(factory, fingerprint, https_origin, name, config)` for the included service.
3. Direct guests call `join` with numeric IPv4 endpoint and role-specific invite. Hosted guests choose a `Room` from `Directory` and call `join_relay`. Open LAN advertisements include separate player/spectator capabilities for one-click joining.
4. The host calls `start_match` after a player connects. Every instance resets with the shared random match seed. A real game's reset callback should enter character select.
5. During `Playing`, call `tick(local_pad)` once per due logic tick. If false, keep polling and wait; do not advance the scheduling frame or discard the tick.
6. Spectators call `catch_up(budget)`, then render their local machine. They never send player inputs.
7. Consume `take_audio()` and `take_effects()` once and commit them to host APIs. `end_match` returns peers to the lobby; `leave` closes a session.

The example maps the local P1 profile to the local online player, including the guest's slot 2. Offline two-player mode uses both profiles.

## Timing and side effects

Use `TickRate` for the original rational rate. For example, **1149/20 = 57.45 Hz** logic can present independently at 60 Hz. The same rational rate must enter the fingerprint and scheduler. `deadline()` bounds catch-up after a stall by moving the host time origin; it never skips simulated ticks. The example runs 60/1 Hz.

At other audio/tick ratios, keep a deterministic fractional sample accumulator in the snapshot. Rendering and device I/O stay outside `step`, which may execute repeatedly during rollback. Return PCM and irreversible event descriptions; rollback commits them once after confirmation. This correctness baseline intentionally adds confirmed-audio latency.

Offline menus may pause. Online menus must keep transport and logic running; the supplied frontend sends neutral gameplay input while open. Disable reset/save/service changes online unless they are agreed deterministic commands. Never send local debug memory edits to another computer.

For every new adapter, compare independent instances over long input recordings, inject delay/loss/duplication/reordering, and include transitions, corners, RNG, audio and save/load boundaries. Then test two Windows machines over LAN and the deployed relay. The host framework cannot fix an inaccurate or nondeterministic game adapter.

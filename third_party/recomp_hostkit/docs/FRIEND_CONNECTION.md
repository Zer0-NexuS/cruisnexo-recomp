# Connect a friend from your own UI

Use `RecompHostKit::Net` and `include/recomp_hostkit/online_ui.hpp`.
`rhk::online::Controller` is a UI-facing backend with no renderer or control
mapping dependency. It owns the lobby directory, session and transport.

## Host, select a lobby, join, play

1. Deploy `service/relay.ts` once behind valid HTTPS/WSS. Configure that
   service origin in both applications. Use RecompHostKit as the service's
   project/build root; Docker and Railway files are included.
2. Player A presses Host Online and names the lobby.
3. Player B presses Refresh, selects that lobby and presses Join.
4. After authentication, both engines reset with a shared seed. The host
   automatically starts the synchronized game when the friend connects.
5. Spectate joins a watcher; read `model().spectators` for the eye/count UI.

This hosted path requires no IP exchange, invite-code pasting or router port
forwarding. Game simulation is peer-to-peer; packets travel through the
relay. Direct UDP is also included, but direct Internet hosts normally need
a reachable/forwarded UDP port and may be blocked by CGNAT. Automatic UDP
hole punching/STUN/TURN is not implemented. Use hosted mode for simplicity.

## Bind your UI

| UI action/data | Controller method |
|---|---|
| Host Internet lobby | `host_online(name, config)` |
| Refresh Internet lobbies | `refresh_online()` |
| Read public room rows/status/stats | `model()` |
| Join selected row | `join(row.key, rhk::net::Role::Player)` |
| Spectate selected row | `join(row.key, rhk::net::Role::Spectator)` |
| Host LAN | `host_lan(name, config)` |
| Search LAN | `refresh_lan()` |
| Direct private connection | `join_direct(ipv4_and_port, invitation, role)` |
| Copy direct host invitation | `direct_invitation(role)`; do not log it |
| Leave | `leave()` |
| Return players to lobby | Host calls `return_to_lobby()` |
| Start another race/match with the same friend | Host calls `start()` |

Room keys are stable identities, not changing list indexes. Stale room or
server selections are rejected. Model rows contain public metadata, not
admission tokens/invitations. Display method exceptions as UI notices and
read the model's status/directory_error. Server admission remains authoritative.

Auto-start applies to a new verified player connection. Returning to the
lobby does not immediately restart the match. To require an initial Start
button too, call `auto_start_when_friend_joins(false)`.

## Main loop and game binding

All Controller calls belong to one simulation/UI thread. Transport workers
already have queues. If your UI is on another thread, queue actions to the
simulation thread and send copied Model objects back to the UI.

- Keep calling `poll(monotonic_milliseconds)` while menus are open too.
- Call `tick(local_game_input)` for each due logic tick. Increment your
  schedule counter only on success. If false, retain the tick and poll again;
  never discard a game tick because a packet has not arrived.
- Spectators call bounded `catch_up()`, then render their local machine.
- Fetch `machine()` each render frame; it can change or become null after
  poll/start/end/leave. Do not retain it across those operations.
- Commit `take_audio()` and `take_effects()` once. Irreversible sound/file
  effects must not execute inside a replayable simulation step.
- `model().local_player` is 0 for host,1 for guest, and empty for a spectator.

`tests/ui_bridge_tests.cpp` is a complete small API caller using real UDP.
`demo/main.cpp` contains a complete optional SDL frontend. Your UI can use
only Net; no SDL menu, control remapper or rendering module is required.

Bind your existing native engine with `net::Game` or `CallbackGame`.
Factory must create isolated instances; implement deterministic reset/save/
load/step. Load and validate required game data before enabling Host/Join.
Reset to shared track/car setup or race grid for a racer, and character
selection for a fighter. Both players must be supported by the underlying
engine; networking cannot turn a single-player engine into a two-player one.

Input is one opaque64-bit game word. Use your current input system. Change
Game::predict if one-shot inputs must be cleared during prediction. The kit
does not impose racing or fighting control layouts.

Serialize every future-affecting variable: physics, collisions, RNG, timers,
input buffers, script/audio state and native/HLE device state. Exclude GPU,
socket, window and filesystem handles. Floating-point race physics must be
tested for repeatability with controlled math/compiler settings; unsafe
floating-point optimizations can break rollback. This is a game adapter
requirement, not something the transport fixes automatically.

Use the original rational tick rate for simulation and compatibility identity;
rendering is independent. Hash actual game code/data, input and snapshot
schemas and gameplay rules. Keep connection-level rules fixed while connected.
Native synchronized setup screens can change track/character choices through
ordinary game inputs. Leave before swapping the selected game/ruleset.

## Build and deployment

Set RHK_BUILD_DEMO=OFF and RHK_BUILD_OVERLAY=OFF before add_subdirectory, then
link your UI to RecompHostKit::Net. Net requires C++20/libsodium plus Windows
system libraries, not SDL or compiled game caches. The bundled SDK is x64
MinGW/UCRT; MSVC users should supply an MSVC-compatible libsodium build.
See BUILD.md and service/README.md. No service is deployed by extracting files.

Two players and up to eight spectators. Hosted rooms are open: accounts,
passwords, rankings, host migration and anti-cheat are not included. The
broker is trusted for admission. Keep packet/role/parser limits and validate
logical game inputs. There are no game-file, executable, arbitrary-memory or
remote save-state upload messages. Production TLS and edge throttling remain
deployment responsibilities; no exploit-free guarantee is possible.

Spectators replay confirmed inputs from the shared seed, using local state
only. New late joins need retained history from frame zero: the default
262144-frame history is about72.8 minutes at60Hz. Existing watchers can
continue if they keep up. NETWORK.md documents all protocol limits.

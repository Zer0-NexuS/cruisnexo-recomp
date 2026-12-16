# Networking, protocol and boundaries

Protocol **RHK1 / version 1** is independent of any existing game's online service. It supports two players and up to eight spectators. Spectators simulate confirmed input replay from the shared reset seed; save states remain local.

| Mode | Connection | Requirements |
|---|---|---|
| LAN | UDP discovery 29871; game traffic defaults to UDP 29870 | Same broadcast domain; host firewall permits UDP |
| Private direct Internet | Numeric IPv4 endpoint plus role-specific invite | Reachable host/public IPv4 and usually UDP forwarding; CGNAT may prevent it |
| Hosted Internet | HTTPS room list/admission, WSS packet relay | Deploy the included service behind valid TLS; clients need no forwarded port |

An invitation is 101 ASCII characters: `RHK:` + 32 hex room-ID characters + `:` + 64 hex secret characters. Player and spectator secrets differ. An invite authorizes a role, not a human identity. Open LAN discovery intentionally advertises these capabilities to the local network; use a trusted LAN. Compatible hosted clients see the service's open lobbies. Account login, room passwords, ranking and anti-cheat are not included.

The directory exposes metadata only. HTTPS admission returns a short-lived role-bound Bearer token and only that role's invitation. WinHTTP validates TLS, rejects redirects and sends the token in the Authorization header, not a URL. Network workers use bounded queues; simulation polls complete packets. Closing during initial admission may wait for the bounded HTTP worker timeout.

Handshake authentication covers the invite, role, ephemeral X25519 key, game identity and transcript. libsodium derives directional keys; XChaCha20-Poly1305 authenticates/encrypts traffic. Sequence numbers and a 128-packet replay window reject replays. Packet/role/length/frame/count checks precede use. The core clears owned key material where practical; UI/HTTP strings may retain transient allocator copies. Never log secrets.

Packets are at most 512 bytes, with a 32-byte header and 192-byte handshake. The relay adds a two-byte routing ID, for 514-byte binary WebSocket messages. Admission fixes sender identity/role; the relay rewrites source IDs. Spectators cannot send player-input commands. Input batches have at most 16 entries, with frame bounds below 2^40. Malformed authenticated streams close the peer/session.

No protocol or service endpoint transfers remote save states, game files, DLLs, executable code, filesystem paths, arbitrary memory writes or uploaded files. Game input is bounded opaque data; adapters must decode only documented controls and must not treat input as a pointer, shell command or host-file operation.

The Windows metadata parser limits replies to 64 KiB, depth eight, bounded containers/strings, integer metadata and unique keys. Relay inbound/outbound queues cap at 2,048 packets, control queue at eight. The service caps rooms at 128, seats at two players/eight spectators, bodies at 2,048 bytes with an eight-second absolute read deadline, application-checked headers at 4 KiB/32 entries, and pending requests at 256. It enforces global/per-peer token buckets and WebSocket backpressure. Browser Origin headers, unexpected fields and query strings are rejected.

The hosted broker is trusted: it receives role secrets for admission and can grant capabilities. Encryption does not make the broker zero-trust or prevent a malicious player cheating. Checksums detect divergence; they do not prove honest inputs. No exploit-free guarantee is possible. Infrastructure must supply TLS and volumetric DDoS protection. Do not expose a game's debug interface publicly.

Input delay is 0–6 frames; prediction is 2–12. Rollback retains 128 input records and 14 local snapshots. Begin/End lifecycle controls also use an authenticated sequence fence, and Status watermarks are bound to the current match, so delayed unseen packets cannot resurrect a prior match. Confirmed audio/effects are emitted once. Checksums are available every 30 frames and exchanged periodically. Missing remote input stalls logic. Connections/input stalls time out at ten seconds; handshakes at 15 seconds. Relay disconnect detection can take that timeout.

The host keeps 262,144 confirmed input pairs (4 MiB). Late spectators replay from frame zero, never from remote state. New spectators cannot join after history no longer includes zero—about 72.8 minutes at 60 Hz. Restart the match to reset history. Existing spectators must keep up with retained replay. Host departure closes the room; player departure returns peers to the lobby. Host migration and player mid-match reconnect are outside this version. The service is single-instance/in-memory; restart closes rooms. Multiple replicas require shared ownership/routing work.

Primary references: https://doc.libsodium.org/key_exchange, https://doc.libsodium.org/secret-key_cryptography/aead, https://learn.microsoft.com/en-us/windows/win32/winhttp/concurrency-in-winhttp, https://bun.sh/docs/runtime/http/websockets. Exact executed checks and deployment limits are in `evidence/VALIDATION.md`.

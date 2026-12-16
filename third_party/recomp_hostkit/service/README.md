# Hosted directory and relay

Deploy this as an independent service and configure its HTTPS origin in the game. No deployment happens automatically, and this package does not modify the Tattoo game's service.

From package root, using Bun 1.4.4:

```sh
PORT=34280 bun run service/relay.ts
```

Windows PowerShell equivalent: set `$env:PORT = "34280"`, then run `bun run service/relay.ts`.

Container build context is the **RecompHostKit directory**:

```sh
docker build -f service/Dockerfile -t recomp-hostkit-relay .
docker run --rm -p 34280:34280 -e PORT=34280 recomp-hostkit-relay
```

The internal listener is HTTP. Put it behind a valid HTTPS/WSS proxy permitting WebSocket upgrades and pings. The Windows client intentionally accepts HTTPS origins only. Set `PORT`; health endpoint is `/health`. Use one in-memory replica; restarts close rooms. No database is required. For Railway, select `service/railway.json` as configuration path and keep repository root as build context. Other container hosts work too. Use a separate service/project, not an existing game's relay.

Apply infrastructure-level TLS/rate/DDoS controls. Application quotas use the runtime peer address; proxied clients may share a quota. Configure trusted edge throttling rather than trusting arbitrary X-Forwarded-For headers.

| Route | Function |
|---|---|
| `GET /health` | Health/protocol |
| `GET /api/v1/rooms` | Public room metadata; client filters game fingerprint |
| `POST /api/v1/rooms` | Create room, return host admission |
| `POST /api/v1/rooms/{id}/join` | Player/spectator admission |
| `GET /ws/{id}/{peer}` | WebSocket upgrade using Authorization Bearer header |
| `DELETE /api/v1/rooms/{id}` | Leave/close using Bearer admission |

Creation fields: `protocol`, `id` (32 hex), `name` (1–24 restricted ASCII), `game` (64 hex), `delay` (0–6), `prediction` (2–12), separate nonzero player/spectator secrets (64 hex each). Join fields: `protocol`, `game`, `role` (`player` or `spectator`). Secrets never appear in the public room list. The host sends match-status controls over its authenticated socket. Binary relay messages add two-byte routing IDs fixed by admission on forwarding.

Run `node service/service_tests.mjs` on Node 24 or `bun service/service_tests.mjs`. Tests inject transport callbacks; they do not launch Bun's production listener. Before production use, test the actual container/TLS proxy with two Windows clients on different networks, a spectator, disconnects and restarts.

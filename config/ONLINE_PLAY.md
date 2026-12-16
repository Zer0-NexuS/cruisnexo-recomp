# Play with friends

1. The host opens **Home → Online Play → Host Lobby**.
2. Friends open **Home → Online Play → Join Lobby** and select the host's name.
3. Everyone selects **Ready**. The host chooses **Start Race**.

All players need D36. A lobby holds up to four players including the host.
Set your player or lobby name under **Online Play → Advanced**.

**LOCAL** means the host was found on your local network. **DIRECT** means
the lobby was found on the internet. Both use a direct, encrypted connection
to the host for the original cabinet-link packets. The built-in public
directory at ntfy.sh carries the lobby listing and direct-connection
coordination, including the display name and reachable address. No account or server URL is required.

For internet hosting, the game can coordinate a direct UDP connection using the
public endpoints discovered with STUN. It also tries PCP, NAT-PMP, and UPnP
router mappings. **Listed on your local network** means the host could not
publish a public UDP endpoint. **Direct internet connection timed out**
means the PCs did not establish a direct connection. Some routers and
firewalls prevent direct UDP even when a lobby is visible.

On exit, the game saves the discovery and connection stages to
`network.json`. The existing `COLLECT_LOGS.cmd` includes that file.
Private invitations and optional ranked play are under **Advanced**.
Global standings require the shared ranked-service configuration.

The game services race sockets while the presentation thread is busy.
The receiver can confirm that a packet is safely buffered while its
cabinet FIFO catches up. Queued data still arrives in order.
A nonresponsive peer has a 20-second race timeout. A peer that continues
confirming a blocked receive queue has up to 30 seconds to resume.
A genuine link failure opens Online Play with its reason.

`performance.csv` now includes the linked-session state, peak peer RTT,
and packet counters aligned with frame timing. `network.json` captures
the outstanding message, retry count, receive-queue state and time
since the last authenticated packet when delivery fails.

The game exchanges each outgoing and incoming cabinet batch under one lock.
The game and socket worker service active races independently of presentation.

In the D35 baseline audit, a simulated 80 ms round trip with one dropped
datagram produced 43 ms p95 ordered delivery. D35 also delivered all 72
packets exactly once and in order after an 8.6-second receiver stall.
Live Windows racing and latency remain unverified.

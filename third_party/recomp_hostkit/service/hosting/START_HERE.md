# Set up the lobby and leaderboard

Open `SETUP.html` on the project owner's computer. It prepares a one-time
Docker server installation using your domain and your hosting account. Use
one server for all players who should share the same lobby list and standings.

Once `https://YOUR-DOMAIN/health` returns `ok: true` and
`leaderboard: true`, put that HTTPS origin in
`defaults/online_server.txt` inside the Windows game package before sharing
it. Players can also enter the address in **Online Play → Advanced**.

To upgrade an existing deployment, replace the service sources, rebuild the
image with `docker compose up -d --build`, and retain the `standings`
volume. The service stores ranked outcomes in `results.jsonl` on that
volume. Back up the volume before a server migration. A public deployment
needs inbound TCP 80/443 and UDP 29870. The original game ROM stays on each
player's PC.

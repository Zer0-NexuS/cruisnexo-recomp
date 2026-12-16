#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")"
command -v docker >/dev/null || { echo 'Use a server with Docker already installed. See START_HERE.md.'; exit 1; }
docker compose version >/dev/null || { echo 'Docker Compose is required. Choose the Docker server image in START_HERE.md.'; exit 1; }
read -r -p 'Lobby domain (example: play.yourdomain.com): ' lobby_domain
[[ "$lobby_domain" =~ ^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$ && "$lobby_domain" == *.* && ${#lobby_domain} -le 200 ]] || { echo 'Enter a domain name only, without https:// or a path.'; exit 1; }
read -r -p 'Server public IPv4 address (from your server dashboard): ' lobby_ipv4
IFS=. read -r -a lobby_octets <<< "$lobby_ipv4"
[[ ${#lobby_octets[@]} -eq 4 ]] || { echo 'Use an IPv4 address.'; exit 1; }
for lobby_octet in "${lobby_octets[@]}"; do [[ "$lobby_octet" =~ ^[0-9]{1,3}$ ]] && ((10#$lobby_octet <= 255)) || { echo 'Invalid IPv4 address.'; exit 1; }; done
umask 077
printf 'LOBBY_DOMAIN=%s\nPUBLIC_IPV4=%s\n' "$lobby_domain" "$lobby_ipv4" > .env
# Only this application's containers/ports are changed. Existing firewall rules
# are preserved; cloud firewall rules are set in the hosting dashboard.
docker compose config --quiet
docker compose up -d --build
printf '\nServer started. HTTPS certificate setup may take a few minutes.\n'
printf 'Open https://%s/health and look for "ok":true.\n' "$lobby_domain"
printf 'Enter https://%s in the game: Online Play > Advanced > Lobby Server.\n' "$lobby_domain"
printf 'Friends only need the copied lobby invite. No hosting account is needed.\n'

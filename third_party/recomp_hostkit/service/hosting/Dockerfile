FROM oven/bun:1.4.4-alpine
WORKDIR /app
COPY relay.ts leaderboard.mjs ./
RUN mkdir -p /var/lib/cruisn && chown bun:bun /var/lib/cruisn
USER bun
EXPOSE 34280/tcp 29870/udp
CMD ["bun", "run", "relay.ts"]

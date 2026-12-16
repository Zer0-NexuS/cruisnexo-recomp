FROM oven/bun:1.4.4-alpine
WORKDIR /app
COPY service/relay.ts service/leaderboard.mjs ./
RUN mkdir -p /var/lib/cruisn && chown bun:bun /var/lib/cruisn
USER bun
ENV LEADERBOARD_PATH=/var/lib/cruisn/results.jsonl
VOLUME /var/lib/cruisn
ENV PORT=34280 HOST=0.0.0.0
EXPOSE 34280
CMD ["bun", "run", "relay.ts"]

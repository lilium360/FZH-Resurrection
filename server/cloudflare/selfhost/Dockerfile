# The server in a container: see docs/self-hosting.md. Built from server/cloudflare:
#   docker compose -f selfhost/docker-compose.yml up -d --build
FROM node:22-trixie-slim
ENV NODE_ENV=production DATA_DIR=/data
WORKDIR /server
COPY package.json package-lock.json ./
RUN npm ci --omit=dev --no-audit --no-fund
COPY wrangler.toml ./
COPY src src
COPY tools tools
COPY selfhost selfhost
RUN mkdir /data && chown node:node /data
USER node
VOLUME /data
EXPOSE 31313
HEALTHCHECK --interval=30s --timeout=5s --start-period=20s CMD node -e "fetch('http://127.0.0.1:' + (process.env.PORT || 31313) + '/status').then((r) => process.exit(r.ok ? 0 : 1), () => process.exit(1))"
CMD ["node", "selfhost/serve.mjs"]

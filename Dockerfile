FROM node:24-alpine AS build
ARG ALPINE_MIRROR
RUN if [ -n "$ALPINE_MIRROR" ]; then \
      sed -i "s|^https://.*/v|${ALPINE_MIRROR%/}/v|" /etc/apk/repositories; \
    fi && apk add --no-cache g++
WORKDIR /app
COPY scripts/build.mjs ./scripts/
COPY cpp/ ./cpp/
RUN node scripts/build.mjs

FROM node:24-alpine
WORKDIR /app
ENV NODE_ENV=production HOST=0.0.0.0 PORT=8080 BURGUNDY_ENGINE=/app/build/burgundy
COPY --from=build /app/build/burgundy ./build/burgundy
COPY scripts/build.mjs scripts/serve.mjs ./scripts/
COPY web/ ./web/
USER node
EXPOSE 8080
HEALTHCHECK --interval=30s --timeout=5s --start-period=5s --retries=3 \
  CMD wget -q -O /dev/null --header='Content-Type: application/json' \
    --post-data='{"count":2,"seed":1,"history":[]}' "http://127.0.0.1:${PORT}/api/game" || exit 1
CMD ["node", "scripts/serve.mjs"]

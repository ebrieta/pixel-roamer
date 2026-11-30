#!/bin/sh
set -eu

set -- --bind "${BIND:-0.0.0.0}" --port "${PORT:-8767}" \
    --relay-buffer-kb "${RELAY_BUFFER_KB:-512}" \
    --transcode-kbps "${TRANSCODE_KBPS:-0}" \
    --refresh-hours "${REFRESH_HOURS:-0}" \
    --catalog-path /data/catalog/global-catalog.json \
    --data-dir /var/lib/pixel-roamer

if [ -n "${UPSTREAM_PROXY:-}" ]; then
    export HTTP_PROXY="$UPSTREAM_PROXY" HTTPS_PROXY="$UPSTREAM_PROXY"
    export http_proxy="$UPSTREAM_PROXY" https_proxy="$UPSTREAM_PROXY"
fi

exec python3 /app/tools/preview_server.py "$@"

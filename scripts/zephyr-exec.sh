#!/bin/sh
set -eu

repo_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$repo_root"

workdir="${ZEPHYR_WD:-/workspace}"

if ! docker compose ps --services --filter status=running | grep -qx zephyr; then
    docker compose up -d zephyr >/dev/null
fi

exec docker compose exec -T -w "$workdir" zephyr sh -c "$*"
